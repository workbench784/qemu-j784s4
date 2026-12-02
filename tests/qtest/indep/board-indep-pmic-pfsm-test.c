/*
 * Independent tests for the board devices, part 5: the TPS6594133A-Q1
 * PMIC's power sequences (what each PFSM transition switches), retention,
 * wake-up sources, warm resets, error handling, the ESM in PWM mode and
 * with ENABLE_DRV.
 *
 * Written from TI's documents only:
 *  - SLVUCI2A chapter 5 (Figure 5-1, Table 5-1, sequences 5.3.1-5.3.9 with
 *    their figures 5-2..5-13), chapter 6 (I2C examples), chapter 2.2
 *    (GPIO8/GPIO10 as power-group interrupts), Tables 4-3..4-10, Table 7-1;
 *  - SLVSEA7B 8.3.2 (regulators), 8.3.8 (nRSTOUT, EN_DRV), 8.3.12 (ESM),
 *    8.4.1.1 (fixed FSM), 8.4.1.2.4 (ON/OFF requests, NSLEEP, WKUP,
 *    LP_WKUP), 8.4.1.3 (error handling), 8.4.1.7 (register domains), 8.7.1;
 *  - third reading: Linux tps6594-pfsm.c, tps6594-esm.c, rtc-tps6594.c,
 *    U-Boot esm_pmic.c, the PDK's pmic driver (ti/drv/pmic/src).
 * Sources and the black-box pin names: board-indep-pmic.h.
 *
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "board-indep-pmic.h"

#define US   1000ll
#define SEC  1000000000ll

/* The resources of the sequences (SLVUCI2A Figures 5-2..5-13). */
#define R_B12 0x001     /* BUCK12  VDD_DDR_1V1   (BUCK1_EN, two-phase) */
#define R_B3  0x002     /* BUCK3   VDD_RAM_0V85 */
#define R_B4  0x004     /* BUCK4   VDD_IO_1V8 */
#define R_B5  0x008     /* BUCK5   VDD_MCU_0V85 */
#define R_L1  0x010     /* LDO1    VDD_MCUIO_1V8 */
#define R_L2  0x020     /* LDO2    MCU3V3_VIO */
#define R_L3  0x040     /* LDO3    VDD_DLL_0V8 */
#define R_L4  0x080     /* LDO4    VDA_MCU_1V8 */
#define R_G5  0x100     /* GPIO5   EN_GPIO_RET */
#define R_G6  0x200     /* GPIO6   EN_DDR_RET */
#define R_G9  0x400     /* GPIO9   EN_3V3_VIO */
#define R_CORE (R_B12 | R_B3 | R_B4 | R_B5 | R_L1 | R_L2 | R_L3 | R_L4)
#define R_MCU  (R_B5 | R_L1 | R_L2 | R_L4)       /* on in MCU ONLY */
#define R_SOC  (R_B3 | R_B4 | R_L3)               /* off in MCU ONLY */

#define BOTH_RST (STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN)

#define BUCK2_CTRL    0x06
#define BUCK4_CTRL    0x0a
#define BUCK5_CTRL    0x0c
#define BUCK3_VOUT_1  0x12
#define BUCK5_VOUT_1  0x16
#define LDO1_CTRL     0x1d
#define LDO2_CTRL     0x1e
#define LDO4_CTRL     0x20
#define LDO1_VOUT     0x23
#define RAIL_SEL_2    0x42
#define FSM_TRIG_MASK_2 0x47
#define MASK_LDO1_2   0x4c
#define MASK_MODERATE 0x54
#define INT_LDO_VMON  0x5f
#define INT_LDO1_2    0x60
#define STAT_MISC     0x74
#define ESM_SOC_DELAY1 0x99
#define ESM_SOC_DELAY2 0x9a
#define ESM_SOC_MODE   0x9b
#define ESM_SOC_HMAX   0x9c
#define ESM_SOC_HMIN   0x9d
#define ESM_SOC_LMAX   0x9e
#define ESM_SOC_LMIN   0x9f
#define ESM_SOC_ERR_CNT 0xa0

/* A read that survives the SoC having been reset by nRSTOUT. */
static int rdx(QTestState *qts, uint8_t reg)
{
    int v = pm_rd(qts, reg);

    if (v < 0) {
        bi2c_init(qts, BI2C_WKUP0);
        v = pm_rd(qts, reg);
    }
    return v;
}

static unsigned rails(QTestState *qts)
{
    static const struct { uint8_t reg, bit; unsigned r; } t[] = {
        { BUCK1_CTRL, 1, R_B12 }, { BUCK3_CTRL, 1, R_B3 },
        { BUCK4_CTRL, 1, R_B4 }, { BUCK5_CTRL, 1, R_B5 },
        { LDO1_CTRL, 1, R_L1 }, { LDO2_CTRL, 1, R_L2 },
        { LDO3_CTRL, 1, R_L3 }, { LDO4_CTRL, 1, R_L4 },
        { GPIO_OUT_1, 0x10, R_G5 }, { GPIO_OUT_1, 0x20, R_G6 },
        { GPIO_OUT_2, 0x01, R_G9 },
    };
    unsigned r = 0;

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v = rdx(qts, t[i].reg);

        if (v >= 0 && (v & t[i].bit)) {
            r |= t[i].r;
        }
    }
    return r;
}

static int nrst(QTestState *qts)
{
    int v = rdx(qts, ENABLE_DRV_STAT);

    return v < 0 ? -1 : (v & BOTH_RST);
}

static QTestState *pf_start(void)
{
    QTestState *qts = pm_start();

    pm_wd_find(qts);
    pm_stay_active(qts);
    pm_clear_ints(qts);
    return qts;
}

static void settle(QTestState *qts)
{
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);
}

/* NSLEEP2B:NSLEEP1B (SLVUCI2A Table 6-2) */
static void nsleep(QTestState *qts, uint8_t bits)
{
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, bits, 0xfc);
    settle(qts);
}

/* I2C_7 (DDR retention) and I2C_5 (GPIO retention) */
static void i2c_ret(QTestState *qts, bool i2c7, bool i2c5)
{
    pm_wrm(qts, FSM_I2C_TRIGGERS, (i2c7 ? 0x80 : 0) | (i2c5 ? 0x20 : 0),
           0x5f);
}

/* SLVUCI2A 6.3: STANDBY through I2C_0 with the NSLEEP bits masked. */
static void standby_i2c0(QTestState *qts, bool lp)
{
    pm_wrm(qts, RTC_CTRL_2, lp ? 0x08 : 0x00, 0xf7);
    pm_wrm(qts, CONFIG_1, 0xc0, 0x3f);
    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x01, 0xfe);
}

static void rtc_set_hms(QTestState *qts, uint8_t ss, uint8_t mm, uint8_t hh)
{
    const uint8_t t[6] = { ss, mm, hh, 0x05, 0x09, 0x08 };

    pm_wrm(qts, RTC_CTRL_1, 0x00, 0xfe);
    for (int i = 0; i < 6; i++) {
        pm_wr(qts, RTC_SECONDS + i, t[i]);
    }
}

/* U-Boot esm_pmic.c order: clear, configure, unmask, start. */
static void esm_mcu(QTestState *qts, uint8_t mode, uint8_t d1, uint8_t d2)
{
    pm_pin(qts, "nerr-mcu", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_MCU_DELAY1_REG, d1);
    pm_wr(qts, ESM_MCU_DELAY2_REG, d2);
    pm_wr(qts, ESM_MCU_MODE_CFG, mode);
    pm_wr(qts, MASK_ESM, 0x07);
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
}

/* 8.7.1.193: with WD_EN = 0 and no interrupt pending ENABLE_DRV can be set. */
static void wd_off(QTestState *qts)
{
    if (pm_wd_bus) {
        wd_wr(qts, WD_THR_CFG, 0xbf);
    }
    pm_clear_ints(qts);
}

/* ------------------------------------------------------------------ */
/* What the sequences switch                                           */

/*
 * B-PFSM-1.  SLVUCI2A 5.3.8 TO_ACTIVE (Figure 5-11) and 4.3/4.4: "After
 * the Section 5.3.8 sequence has completed, the BUCKx_EN bit is set for
 * BUCK1, BUCK3, BUCK4, and BUCK5 ...  The BUCKx_RV_SEL bit is cleared for
 * all BUCKs"; "the LDOx_EN and LDOx_VMON_EN bits are set and the
 * LDOx_RV_SEL bit is cleared for all LDOs"; 5.3.8: "the PMIC clears
 * SPMI_LPM_EN and LPM_EN and sets AMUXOUT_EN and CLKMON_EN ...  At the end
 * of the TO_ACTIVE sequence the 'FORCE_EN_DRV_LOW' bit is cleared".
 */
static void test_active_rails(void)
{
    QTestState *qts = pm_start();
    static const uint8_t bucks[] = { BUCK1_CTRL, BUCK3_CTRL, BUCK4_CTRL,
                                     BUCK5_CTRL };

    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(pm_rd(qts, MISC_CTRL) & 0x1f, 0x1b);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & 0x18, 0x00);
    for (size_t i = 0; i < ARRAY_SIZE(bucks); i++) {
        CKH(pm_rd(qts, bucks[i]) & 0x81, 0x01);      /* EN, RV_SEL clear */
    }
    CKH(pm_rd(qts, BUCK2_CTRL) & 0x81, 0x00);        /* phase 2 of BUCK12 */
    for (int r = LDO1_CTRL; r <= LDO4_CTRL; r++) {
        CKH(pm_rd(qts, r) & 0x91, 0x11);             /* EN, VMON_EN */
    }
    b_ck_end(qts, "SLVUCI2A 4.3/4.4/5.3.8: register state after TO_ACTIVE "
             "(EN bits, RV_SEL cleared, LDO VMON_EN, MISC_CTRL 0x1B, "
             "FORCE_EN_DRV_LOW 0)");
}

/*
 * B-PFSM-2.  GPIO9 is EN_3V3_VIO (SLVUCI2A Table 2-5 "GPIO_9 GPO
 * EN_3V3_VIO"): Table 7-1 "GPIO9 starts as an input to set WD_PWRHOLD bit,
 * then changes to an output"; first resource of TO_ACTIVE (Figure 5-11,
 * 0 us), switched off in TO_MCU (3500 us) and TO_STANDBY (3500 us).
 * HW-VERIFY(board): after power-up GPIO9_CONF reads direction = output with
 * function GPIO9 and GPIO9_OUT = 1; TI: SLVUCI2A Table 7-1 says only that
 * the pin "changes to an output", Table 4-6 lists the NVM value (input,
 * DISABLE_WDOG); check: read 0x48:0x39 and 0x48:0x3E on the EVM in ACTIVE.
 */
static void test_gpio9_en_3v3_vio(void)
{
    QTestState *qts = pf_start();

    CKH(pm_rd(qts, GPIO_CONF(9)) & 0xe1, 0x01);
    CKH(rails(qts) & R_G9, R_G9);
    i2c_ret(qts, false, false);
    nsleep(qts, 0x02);                               /* MCU ONLY */
    CKH(rails(qts) & R_G9, 0);
    nsleep(qts, 0x03);
    CKH(rails(qts) & R_G9, R_G9);
    pm_pin(qts, "enable", 0, 0);                     /* STANDBY */
    settle(qts);
    CKH(rails(qts) & R_G9, 0);
    b_ck_end(qts, "SLVUCI2A Table 2-5/7-1, Figures 5-3/5-10/5-11: GPIO9 is "
             "the output EN_3V3_VIO, high in ACTIVE, low in MCU ONLY and "
             "STANDBY");
}

/*
 * B-PFSM-3.  SLVUCI2A 5.3.7 TO_MCU with I2C_7 low (Figure 5-10): off
 * nRSTOUT_SoC, BUCK12, GPIO6, BUCK3, LDO3, BUCK4; on LDO2, LDO4, LDO1,
 * BUCK5, nRSTOUT.  First instruction "REG_WRITE_MASK_IMM ADDR=0x81
 * DATA=0x18 MASK=0xE1" (AMUXOUT_EN, CLKMON_EN set; LPM_EN, NRSTOUT_SOC
 * cleared), last ones clear FORCE_EN_DRV_LOW and set NRSTOUT.
 */
static void test_mcu_only_no_ddr(void)
{
    QTestState *qts = pf_start();

    i2c_ret(qts, false, false);
    nsleep(qts, 0x02);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE | R_G6), R_MCU);
    CKH(pm_rd(qts, MISC_CTRL) & 0x1f, 0x19);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & 0x18, 0x00);
    nsleep(qts, 0x03);                               /* trigger A */
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(pm_rd(qts, MISC_CTRL) & 0x1f, 0x1b);
    b_ck_end(qts, "SLVUCI2A 5.3.7 Figure 5-10: MCU ONLY without DDR "
             "retention keeps LDO1/LDO2/LDO4/BUCK5, switches BUCK12, BUCK3, "
             "BUCK4, LDO3, GPIO6 off");
}

/*
 * B-PFSM-4.  SLVUCI2A 5.3.7 TO_MCU with I2C_7 high (Figure 5-9): "If the
 * I2C_7 bit is high, then VDD_DDR_1V1 and EN_DDR_RET are enabled": BUCK12
 * stays on and GPIO6 is high; BUCK3, LDO3, BUCK4 off.
 */
static void test_mcu_only_ddr(void)
{
    QTestState *qts = pf_start();

    i2c_ret(qts, true, false);
    nsleep(qts, 0x02);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE | R_G6), R_MCU | R_B12 | R_G6);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS) & 0x80, 0x80);  /* not self-clearing */
    b_ck_end(qts, "SLVUCI2A 5.3.7 Figure 5-9: MCU ONLY with I2C_7 keeps "
             "BUCK12 (VDD_DDR_1V1) on and sets GPIO6 (EN_DDR_RET)");
}

/*
 * B-PFSM-5.  SLVUCI2A 5.3.9 TO_RETENTION with I2C_5 = I2C_7 = 0 (Figure
 * 5-12): both resets low, GPIO5, GPIO6 low, every BUCK and LDO off; "At the
 * end of the sequence, the PMIC set the LPM_EN and clear the AMUXOUT_EN";
 * 5.1 Retention: "ENABLE_DRV bit is cleared by the device in this state".
 * Table 5-1 trigger 21 (NSLEEP1 low, NSLEEP2 low), SLVSEA7B Table 8-20:
 * from S2R NSLEEP2 0->1 with NSLEEP1 = 0 is trigger B (MCU ONLY), then
 * NSLEEP1 0->1 trigger A (ACTIVE).
 */
static void test_retention_plain(void)
{
    QTestState *qts = pf_start();

    wd_off(qts);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    i2c_ret(qts, false, false);
    nsleep(qts, 0x00);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & (R_CORE | R_G5 | R_G6), 0);
    CKH(rdx(qts, MISC_CTRL) & 0x17, 0x04);
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(rdx(qts, DEV_REV) >= 0, 1);                  /* LDOVINT stays on */
    nsleep(qts, 0x02);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE & ~R_B12), R_MCU);      /* BUCK12: B-PFSM-3 */
    nsleep(qts, 0x03);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    b_ck_end(qts, "SLVUCI2A 5.3.9 Figure 5-12: RETENTION without I2C_5/I2C_7 "
             "switches everything off, LPM_EN set, ENABLE_DRV cleared; "
             "trigger B to MCU ONLY, A to ACTIVE");
}

/*
 * B-PFSM-6.  SLVUCI2A 5.3.9 Figure 5-13, Table 6-2: GPIO6 "Set High if
 * I2C_7=1", BUCK12 "Holds Level if I2C_7=1" (DDR retention), GPIO5 "Set
 * High if I2C_5=1" (GPIO retention); the three combinations.  From
 * retention both NSLEEP bits 0->1 is trigger A, straight to ACTIVE.
 */
static void test_retention_ddr_gpio(void)
{
    static const struct { bool i2c7, i2c5; unsigned on; } t[] = {
        { true, true, R_B12 | R_G6 | R_G5 },
        { true, false, R_B12 | R_G6 },
        { false, true, R_G5 },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        QTestState *qts = pf_start();
        unsigned r;

        i2c_ret(qts, t[i].i2c7, t[i].i2c5);
        nsleep(qts, 0x00);
        r = rails(qts) & (R_CORE | R_G5 | R_G6);
        if (r != t[i].on || nrst(qts) != 0) {
            b_note(" [I2C_7=%d I2C_5=%d: on 0x%03x, TI 0x%03x, resets 0x%x]",
                   t[i].i2c7, t[i].i2c5, r, t[i].on, nrst(qts));
        }
        nsleep(qts, 0x03);
        CKH(nrst(qts), BOTH_RST);
        CKH(rails(qts) & R_CORE, R_CORE);
        b_ck_end(qts, "SLVUCI2A 5.3.9 Figure 5-13: DDR retention keeps "
                 "BUCK12 and sets GPIO6, GPIO retention sets GPIO5; rail "
                 "bits B12=1 B3=2 B4=4 B5=8 L1=10 L2=20 L3=40 L4=80 G5=100 "
                 "G6=200");
    }
}

/*
 * B-PFSM-7.  SLVSEA7B Table 8-20: MCU ONLY with NSLEEP2 1->0 is trigger D
 * (S2R); 8.4.1.2.4.3: "NSLEEP1 0->1 transition is ignored if NSLEEP2 is 0"
 * (SLVUCI2A Table 5-1 trigger 22: NSLEEP1 high and NSLEEP2 low is
 * Suspend-to-RAM as well).
 */
static void test_retention_from_mcu_only(void)
{
    QTestState *qts = pf_start();

    i2c_ret(qts, false, false);
    nsleep(qts, 0x02);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    nsleep(qts, 0x00);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    nsleep(qts, 0x01);                               /* NSLEEP1 alone */
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    b_ck_end(qts, "SLVSEA7B Table 8-20 / 8.4.1.2.4.3: MCU ONLY to S2R by "
             "NSLEEP2 1->0; NSLEEP1 0->1 ignored while NSLEEP2 = 0");
}

/*
 * B-PFSM-8.  SLVUCI2A 6.2.3, the first listed sequence: GPIO4 as WKUP1,
 * its falling edge unmasked, NSLEEP bits 00 = TO_RETENTION, "After the
 * GPIO4 has gone low and the PMIC has returned to the ACTIVE state".
 * SLVSEA7B 8.4.1.2.4.4: "The wake request remains active until the
 * GPIOx_INT bit is cleared ...  the device does not react to sleep requests
 * ... After the wake request is canceled, the device returns to the state
 * indicated by the NSLEEP1 and NSLEEP2 signals".
 */
static void test_retention_wkup1(void)
{
    QTestState *qts = pf_start();

    pm_gpio(qts, 4, 1);                              /* 6.2.3 note */
    pm_wrm(qts, GPIO_CONF(4), 0xc0, 0x3f);
    pm_wr(qts, INT_GPIO1_8, 0x08);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xf7);
    nsleep(qts, 0x00);
    CKH(nrst(qts), 0);
    pm_gpio(qts, 4, 0);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(pm_rd(qts, INT_GPIO1_8) & 0x08, 0x08);
    /* the NSLEEP bits still read 00: the pending wake request holds ACTIVE */
    CKH(pm_rd(qts, FSM_NSLEEP_TRIGGERS) & 3, 0);
    qtest_clock_step(qts, 2 * SEC);
    CKH(nrst(qts), BOTH_RST);
    /* cancelled without setting the NSLEEP bits: back to retention */
    pm_wr(qts, INT_GPIO1_8, 0x08);
    settle(qts);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    b_ck_end(qts, "SLVUCI2A 6.2.3 / SLVSEA7B 8.4.1.2.4.4: WKUP1 edge wakes "
             "RETENTION to ACTIVE, the request holds until GPIO4_INT is "
             "cleared, then the NSLEEP bits rule again");
}

/*
 * B-PFSM-9.  SLVUCI2A 6.2.3, the second listed sequence: "the TPS6594133A
 * RTC Timer is used to wake the device from RETENTION to ACTIVE": crystal
 * on, RTC_INTERRUPTS = minute timer + IT_TIMER, start, TO_RETENTION;
 * "After the RTC Timer interrupt has occurred and the PMIC has returned to
 * the ACTIVE state".
 */
static void test_retention_rtc_timer(void)
{
    QTestState *qts = pf_start();

    rtc_set_hms(qts, 0x56, 0x10, 0x02);
    pm_wrm(qts, RTC_CTRL_2, 0x01, 0xfe);
    pm_wrm(qts, RTC_INTERRUPTS, 0x05, 0xf8);
    pm_wrm(qts, RTC_CTRL_1, 0x01, 0xfe);
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    qtest_clock_step(qts, 2 * SEC);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    qtest_clock_step(qts, 3 * SEC);                  /* 02:11:01 */
    bi2c_init(qts, BI2C_WKUP0);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x20);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, ST_RTC_INT);
    b_ck_end(qts, "SLVUCI2A 6.2.3: the RTC timer interrupt wakes RETENTION "
             "to ACTIVE");
}

/*
 * B-PFSM-10.  SLVUCI2A 5.3.2 TO_STANDBY (Figure 5-3), 5.1 STANDBY: "All
 * device resources are powered down ...  EN_DRV is forced low"; at the end
 * "the same AMUXOUT_EN, CLKMON_EN, and LPM_EN bit manipulations"
 * (ADDR=0x81 DATA=0x04 MASK=0xEB: LPM_EN set, AMUXOUT_EN cleared); "The
 * BUCKs are not reset".  SLVSEA7B 8.4.1.7: the LDOVINT registers "retain
 * their values until the device enters the LP_STANDBY state or the BACKUP
 * state": a voltage written before STANDBY is still there after it.
 * HW-VERIFY(board): MISC_CTRL reads AMUXOUT_EN = 0 and LPM_EN = 1 in
 * STANDBY; TI: SLVUCI2A 5.3.2 gives the instruction "ADDR=0x81 DATA=0x04
 * MASK=0xEB" under the comment "Set LPM_EN" (the mask leaves bit 4 to be
 * written 0, as 5.3.9 says in words for retention); check: enter STANDBY
 * by I2C_0 on the EVM and read 0x48:0x81.
 */
static void test_standby_rails(void)
{
    QTestState *qts = pf_start();

    wd_off(qts);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    pm_wr(qts, BUCK3_VOUT_1, 0x55);
    pm_wrm(qts, GPIO_OUT_1, 0x30, 0xcf);             /* GPIO5, GPIO6 high */
    pm_pin(qts, "enable", 0, 0);
    settle(qts);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & (R_CORE | R_G5 | R_G6), 0);
    CKH(rdx(qts, MISC_CTRL) & 0x17, 0x04);
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(rdx(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, 0);
    CKH(rdx(qts, BUCK3_VOUT_1), 0x55);
    pm_pin(qts, "enable", 0, 1);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, BUCK3_VOUT_1), 0x55);
    CKH(rdx(qts, MISC_CTRL) & 0x1f, 0x1b);
    b_ck_end(qts, "SLVUCI2A 5.3.2 Figure 5-3: STANDBY switches every rail, "
             "GPIO5 and GPIO6 off, LPM_EN set, EN_DRV low; LDOVINT registers "
             "kept (SLVSEA7B 8.4.1.7)");
}

/*
 * B-PFSM-11.  SLVUCI2A Table 5-1 trigger 19 "WKUP2 goes high": STANDBY to
 * MCU ONLY (TO_MCU); SLVSEA7B 8.4.1.2.4.4: "if a GPIO pin is configured as
 * a WKUP2 pin, a detected edge wakes up the device to the MCU ONLY state";
 * 8.4.1.2.4.2: after an I2C_0 OFF request with the NSLEEP signals masked
 * the device wakes "through the detection of LP_WKUPn/WKUPn pins".  GPIO3
 * (nERR_SoC in this NVM) is given the function 7h = LP_WKUP2, as 6.3 gives
 * GPIO4 the function 6h.
 */
static void test_standby_wkup2(void)
{
    QTestState *qts = pf_start();

    pm_gpio(qts, 3, 1);
    i2c_ret(qts, false, false);
    pm_wrm(qts, GPIO_CONF(3), 0xe0, 0x1f);
    pm_wr(qts, INT_GPIO1_8, 0x04);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xfb);
    standby_i2c0(qts, false);
    settle(qts);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    pm_gpio(qts, 3, 0);
    settle(qts);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE & ~R_B12), R_MCU);      /* BUCK12: B-PFSM-3 */
    CKH(pm_rd(qts, INT_GPIO1_8) & 0x04, 0x04);
    b_ck_end(qts, "SLVUCI2A Table 5-1 trigger 19 / SLVSEA7B 8.4.1.2.4.4: a "
             "WKUP2 edge wakes STANDBY to MCU ONLY");
}

/*
 * B-PFSM-12.  SLVUCI2A 6.3: "When triggered from I2C_0 the PMIC can be
 * triggered to return to the ACTIVE states by GPIO4, GPIO10, or and RTC
 * timer or alarm"; SLVSEA7B Table 8-17 lists "RTC ALARM Interrupt" and
 * "RTC TIMER Interrupt" as ON requests.  Both, each in its own run.
 */
static void test_standby_rtc_wake(void)
{
    for (int alarm = 0; alarm < 2; alarm++) {
        QTestState *qts = pf_start();
        static const uint8_t al[6] = { 0x00, 0x11, 0x02, 0x05, 0x09, 0x08 };

        rtc_set_hms(qts, 0x56, 0x10, 0x02);
        pm_wrm(qts, RTC_CTRL_2, 0x01, 0xfe);
        if (alarm) {
            bi2c_write_n(qts, PM_BUS, PM_ADDR, ALARM_SECONDS, al, 6);
            pm_wr(qts, RTC_INTERRUPTS, 0x08);
        } else {
            pm_wr(qts, RTC_INTERRUPTS, 0x05);
        }
        pm_wrm(qts, RTC_CTRL_1, 0x01, 0xfe);
        standby_i2c0(qts, false);
        qtest_clock_step(qts, 2 * SEC);
        if (nrst(qts) != 0) {
            b_note(" [%s: not in STANDBY before the event, resets 0x%x]",
                   alarm ? "alarm" : "timer", nrst(qts));
        }
        qtest_clock_step(qts, 3 * SEC);
        bi2c_init(qts, BI2C_WKUP0);
        if (nrst(qts) != BOTH_RST || (rails(qts) & R_CORE) != R_CORE) {
            b_note(" [%s: no wake to ACTIVE: resets 0x%x, rails 0x%03x]",
                   alarm ? "alarm" : "timer", nrst(qts), rails(qts));
        }
        CKH(pm_rd(qts, RTC_STATUS) & 0x60, alarm ? 0x40 : 0x20);
        CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, ST_RTC_INT);
        b_ck_end(qts, "SLVUCI2A 6.3 / SLVSEA7B Table 8-17: RTC alarm and RTC "
                 "timer are ON requests from STANDBY (entered by I2C_0)");
    }
}

/*
 * B-PFSM-13.  SLVSEA7B 8.4.1.1 INIT: "If the device was previously in
 * LP_STANDBY state, it has received an external wake-up signal at the
 * LP_WKUP1/2 pins, the RTC alarm or timer wake-up signal, or an On Request
 * from the nPWRON/ENABLE pin"; 8.3.2.2.2: "The RTC calendar function
 * remains active in the LP_STANDBY state, but the interrupt functions are
 * reduced to maintaining the wake up functions only"; 8.4.1.7: all RTC
 * registers are in the RTC domain (kept).
 */
static void test_lp_standby_rtc_wake(void)
{
    QTestState *qts = pf_start();

    rtc_set_hms(qts, 0x56, 0x10, 0x02);
    pm_wrm(qts, RTC_CTRL_2, 0x01, 0xfe);
    pm_wr(qts, RTC_INTERRUPTS, 0x05);
    pm_wrm(qts, RTC_CTRL_1, 0x01, 0xfe);
    pm_wrm(qts, RTC_CTRL_2, 0x60, 0x9f);             /* STARTUP_DEST ACTIVE */
    standby_i2c0(qts, true);
    qtest_clock_step(qts, 2 * SEC);
    CKT(!bi2c_probe(qts, PM_BUS, PM_ADDR));          /* LDOVINT off */
    qtest_clock_step(qts, 3 * SEC);
    bi2c_init(qts, BI2C_WKUP0);
    CKT(bi2c_probe(qts, PM_BUS, PM_ADDR));
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, RTC_STATUS) & 0x22, 0x22);          /* TIMER, RUN */
    CKH(rdx(qts, RTC_MINUTES), 0x11);
    CKH(rdx(qts, CONFIG_1) & 0xc0, 0x00);            /* LDOVINT: NVM again */
    b_ck_end(qts, "SLVSEA7B 8.4.1.1 INIT: the RTC timer wakes LP_STANDBY; "
             "the RTC runs on through it");
}

/*
 * B-PFSM-14.  SLVSEA7B 8.4.1.2.4.5: "if the pin is configured as an
 * LP_WKUP2 pin, a detected edge wakes up the device to the MCU ONLY state"
 * with the note "the ENABLE_MASK/NPWRON_START_MASK bit must be set to '1'
 * before the device enters LP_STANDBY state in order for the LP_WKUP2 pin
 * to correctly wake up the device to the MCU_ONLY state".
 */
static void test_lp_standby_wkup2(void)
{
    QTestState *qts = pf_start();

    pm_gpio(qts, 3, 1);
    i2c_ret(qts, false, false);
    pm_wrm(qts, GPIO_CONF(3), 0xe0, 0x1f);
    pm_wr(qts, INT_GPIO1_8, 0x04);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xfb);
    pm_wrm(qts, MASK_STARTUP, 0x02, 0xfd);           /* ENABLE_MASK */
    standby_i2c0(qts, true);
    settle(qts);
    CKT(!bi2c_probe(qts, PM_BUS, PM_ADDR));
    pm_gpio(qts, 3, 0);
    settle(qts);
    CKT(bi2c_probe(qts, PM_BUS, PM_ADDR));
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE & ~R_B12), R_MCU);      /* BUCK12: B-PFSM-3 */
    CKH(rdx(qts, GPIO_CONF(3)) & 0xe0, 0xe0);        /* RTC domain kept */
    b_ck_end(qts, "SLVSEA7B 8.4.1.2.4.5: an LP_WKUP2 edge wakes LP_STANDBY "
             "to MCU ONLY (ENABLE_MASK set)");
}

/*
 * B-PFSM-15.  SLVUCI2A Table 5-1 note 8: "Trigger ID 23 [I2C_0] not
 * available until the NSLEEP bits are masked: NSLEEP2_MASK=NSLEEP1_MASK=1"
 * (trigger 17, NSLEEP1 and NSLEEP2 high, has priority and keeps ACTIVE);
 * the bit still self-clears (note 3).
 */
static void test_i2c0_needs_nsleep_mask(void)
{
    QTestState *qts = pf_start();

    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x01, 0xfe);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS) & 1, 0);
    b_ck_end(qts, "SLVUCI2A Table 5-1 note 8: I2C_0 does nothing while the "
             "NSLEEP bits are unmasked and high");
}

/*
 * B-PFSM-16.  SLVUCI2A Figure 5-11, the delays of TO_ACTIVE: GPIO9, LDO2
 * 0 us; LDO4, LDO1, BUCK4 2000 us; BUCK5 3000 us; LDO3 3500 us; BUCK3,
 * BUCK12 8500 us; nRSTOUT, nRSTOUT_SoC 13000 us.  Sampled between the
 * steps after a WKUP1 edge out of STANDBY (SLVUCI2A 6.3).
 */
static void test_to_active_timing(void)
{
    QTestState *qts = pf_start();
    static const struct { int64_t at; unsigned on; int rst; } t[] = {
        { 1000 * US, R_L2, 0 },
        { 2600 * US, R_L2 | R_L4 | R_L1 | R_B4, 0 },
        { 5500 * US, R_L2 | R_L4 | R_L1 | R_B4 | R_B5 | R_L3, 0 },
        { 10500 * US, R_CORE, 0 },
        { 15000 * US, R_CORE, BOTH_RST },
    };
    int64_t now = 0;

    pm_gpio(qts, 4, 1);
    pm_wrm(qts, GPIO_CONF(4), 0xc0, 0x3f);
    pm_wr(qts, INT_GPIO1_8, 0x08);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xf7);
    standby_i2c0(qts, false);
    settle(qts);
    CKH(rails(qts) & R_CORE, 0);
    pm_gpio(qts, 4, 0);
    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        unsigned r;
        int n;

        qtest_clock_step(qts, t[i].at - now);
        now = t[i].at;
        r = rails(qts) & R_CORE;
        n = nrst(qts);
        if (r != t[i].on || n != t[i].rst) {
            b_note(" [at %d us: rails 0x%02x resets 0x%x, TI 0x%02x 0x%x]",
                   (int)(t[i].at / US), r, n, t[i].on, t[i].rst);
        }
    }
    b_ck_end(qts, "SLVUCI2A Figure 5-11: TO_ACTIVE switches the rails on in "
             "steps over 8.5 ms and releases the resets at 13 ms; rail bits "
             "B12=1 B3=2 B4=4 B5=8 L1=10 L2=20 L3=40 L4=80");
}

/*
 * B-PFSM-17.  SLVUCI2A Figure 5-3, the delays of TO_STANDBY: resets, GPIO6,
 * GPIO5 0 us; BUCK12, BUCK3 500 us; LDO3 1000 us; BUCK5 2000 us; BUCK4,
 * LDO1, LDO4 3000 us; GPIO9, LDO2 3500 us.  SLVSEA7B 8.3.8: "At the
 * beginning of a power-down sequence, the PFSM clears these control bits
 * NRSTOUT and NRSTOUT_SOC ... before the ramp-down of the voltage rails".
 */
static void test_to_standby_timing(void)
{
    QTestState *qts = pf_start();
    static const struct { int64_t at; unsigned on; } t[] = {
        { 250 * US, R_CORE },
        { 750 * US, R_CORE & ~(R_B12 | R_B3) },
        { 1500 * US, R_B5 | R_B4 | R_L1 | R_L4 | R_L2 },
        { 2500 * US, R_B4 | R_L1 | R_L4 | R_L2 },
        { 3250 * US, R_L2 },
        { 4500 * US, 0 },
    };
    int64_t now = 0;

    standby_i2c0(qts, false);
    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        unsigned r;
        int n;

        qtest_clock_step(qts, t[i].at - now);
        now = t[i].at;
        r = rails(qts) & R_CORE;
        n = nrst(qts);
        if (r != t[i].on || n != 0) {
            b_note(" [at %d us: rails 0x%02x resets 0x%x, TI 0x%02x 0x0]",
                   (int)(t[i].at / US), r, n, t[i].on);
        }
    }
    b_ck_end(qts, "SLVUCI2A Figure 5-3: TO_STANDBY asserts the resets first "
             "and switches the rails off in steps over 3.5 ms; rail bits "
             "B12=1 B3=2 B4=4 B5=8 L1=10 L2=20 L3=40 L4=80");
}

/* ------------------------------------------------------------------ */
/* Warm resets                                                         */

/* Sample the reset pins every 100 us; returns the low time of the pins in
 * "mask" in ns (0: never low), *other tells whether the other pin fell. */
static int64_t reset_pulse(QTestState *qts, int mask, int64_t span,
                           bool *other)
{
    int64_t low = 0;

    *other = false;
    for (int64_t t = 0; t < span; t += 100 * US) {
        int n = nrst(qts);

        if (n >= 0 && (n & mask) != mask) {
            low += 100 * US;
        }
        if (n >= 0 && (n & (BOTH_RST & ~mask)) != (BOTH_RST & ~mask)) {
            *other = true;
        }
        qtest_clock_step(qts, 100 * US);
    }
    return low;
}

/*
 * B-PFSM-18.  SLVUCI2A 5.3.3 ACTIVE_TO_WARM (Table 5-1 trigger 7, ESM MCU
 * error in ACTIVE): "the nRSTOUT and nRSTOUT_SOC signals are driven low and
 * the recovery count (register RECOV_CNT_REG_1) increments.  Then, all
 * BUCKs and LDOs are reset to their default voltages.  The PMIC remains in
 * the ACTIVE state"; Figure 5-4: both resets high again at 2000 us; "GPIOs
 * do not reset during the sequence"; "Set FORCE_EN_DRV_LOW" at the start,
 * "At the end of the sequence the 'FORCE_EN_DRV_LOW' bit is cleared".
 */
static void test_warm_reset_active(void)
{
    QTestState *qts = pf_start();
    int64_t low;
    bool other;

    wd_off(qts);
    pm_wr(qts, BUCK3_VOUT_1, 0x55);
    pm_wr(qts, LDO1_VOUT, 0x34);
    pm_wrm(qts, GPIO_OUT_1, 0x10, 0xef);             /* GPIO5 high */
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x5a);
    CKH(pm_rd(qts, RECOV_CNT_REG_1) & 0x0f, 0);
    esm_mcu(qts, 0x40, 1, 1);                        /* 2.048 ms each */
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
    pm_pin(qts, "nerr-mcu", 0, 0);
    low = reset_pulse(qts, BOTH_RST, 12 * MS, &other);
    CKT(low >= 1500 * US && low <= 2600 * US);
    if (low < 1500 * US || low > 2600 * US) {
        b_note(" [resets low for %d us, TI 2000 us]", (int)(low / US));
    }
    pm_pin(qts, "nerr-mcu", 0, 1);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 1);
    CKH(rdx(qts, BUCK3_VOUT_1), 0x41);
    CKH(rdx(qts, LDO1_VOUT), 0x38);
    CKH(rdx(qts, GPIO_OUT_1) & 0x10, 0x10);
    CKH(rdx(qts, SCRATCH_PAD_REG_2), 0x5a);
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(rdx(qts, ENABLE_DRV_STAT) & 0x08, 0x00);
    CKH(rdx(qts, INT_ESM) & ESM_MCU_RST, ESM_MCU_RST);
    b_ck_end(qts, "SLVUCI2A 5.3.3 ACTIVE_TO_WARM: both resets low for 2 ms, "
             "RECOV_CNT + 1, BUCK/LDO voltages back to NVM, GPIOs kept, "
             "ENABLE_DRV cleared, still ACTIVE");
}

/*
 * B-PFSM-19.  SLVUCI2A 5.3.6 MCU_TO_WARM (Table 5-1 trigger 10): "The event
 * and sequence originate from the MCU_ONLY state and stays in the MCU_ONLY
 * state.  In the sequence, the recover counter ... is incremented and the
 * nRSTOUT (MCU_PORz) signal is driven low.  The MCU relevant BUCK and LDOs
 * are reset to their default voltages ... and finally the MCU_PORz signal
 * is set high after 2ms" (Figure 5-8: LDO1, LDO4, LDO2, BUCK5, BUCK12).
 */
static void test_warm_reset_mcu_only(void)
{
    QTestState *qts = pf_start();
    int64_t low;
    bool other;

    i2c_ret(qts, true, false);
    nsleep(qts, 0x02);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    pm_wr(qts, BUCK5_VOUT_1, 0x55);
    pm_wr(qts, LDO1_VOUT, 0x34);
    esm_mcu(qts, 0x40, 1, 1);
    pm_pin(qts, "nerr-mcu", 0, 0);
    low = reset_pulse(qts, STAT_NRSTOUT_IN, 12 * MS, &other);
    if (low < 1500 * US || low > 2600 * US) {
        b_note(" [nRSTOUT low for %d us, TI 2000 us]", (int)(low / US));
    }
    pm_pin(qts, "nerr-mcu", 0, 1);
    settle(qts);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & R_CORE, R_MCU | R_B12);
    CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 1);
    CKH(rdx(qts, BUCK5_VOUT_1), 0x41);
    CKH(rdx(qts, LDO1_VOUT), 0x38);
    b_ck_end(qts, "SLVUCI2A 5.3.6 MCU_TO_WARM: nRSTOUT low for 2 ms, "
             "RECOV_CNT + 1, MCU rail voltages back to NVM, still MCU ONLY");
}

/*
 * B-PFSM-20.  SLVUCI2A Table 5-1 trigger 6 "WDOG Error" in ACTIVE runs the
 * same ACTIVE_TO_WARM; SLVSEA7B 8.3.11.3: a Long Window time-out "goes
 * through a warm reset"; RECOV_CNT_REG_1 "is incremented each time PMIC
 * goes through warm reset"; RECOV_CNT_CLR clears it.
 */
static void test_warm_reset_wdog(void)
{
    QTestState *qts = pf_start();

    if (!pm_wd_bus) {
        qtest_quit(qts);
        g_test_skip("no watchdog page found");
        return;
    }
    pm_wr(qts, BUCK3_VOUT_1, 0x55);
    wd_wr(qts, WD_LONGWIN_CFG, 0x01);                /* 125 ms */
    wd_wr(qts, WD_MODE_REG, 0x02);                   /* WD_PWRHOLD off */
    qtest_clock_step(qts, 140 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    bi2c_init(qts, BI2C_MCU0);
    wd_wr(qts, WD_MODE_REG, 0x06);                   /* hold the next one */
    CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 1);
    CKH(rdx(qts, BUCK3_VOUT_1), 0x41);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    pm_wrm(qts, RECOV_CNT_REG_2, 0x10, 0xef);
    CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 0);
    b_ck_end(qts, "SLVUCI2A Table 5-1 trigger 6 / 5.3.3: a watchdog error in "
             "ACTIVE is a warm reset: RECOV_CNT + 1, voltages back to NVM; "
             "RECOV_CNT_CLR clears the counter");
}

/*
 * B-PFSM-21.  SLVUCI2A 5.3.4 ESM_SOC_ERROR (Table 5-1 trigger 8): "the
 * nRSTOUT_SOC signal is driven low and then driven high again after 200 us.
 * There is no change to the power rails."  nRSTOUT stays high.
 */
static void test_esm_soc_error_pulse(void)
{
    QTestState *qts = pf_start();
    int64_t low = 0;
    bool mcu_fell = false;

    pm_wr(qts, BUCK3_VOUT_1, 0x55);
    pm_pin(qts, "nerr-soc", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_SOC_DELAY1, 1);
    pm_wr(qts, ESM_SOC_DELAY2, 1);
    pm_wr(qts, ESM_SOC_MODE, 0x40);
    pm_wr(qts, MASK_ESM, 0x38);
    pm_wr(qts, ESM_SOC_START_REG, 0x01);
    pm_pin(qts, "nerr-soc", 0, 0);
    for (int64_t t = 0; t < 8 * MS; t += 50 * US) {
        int n = nrst(qts);

        if (n >= 0 && !(n & STAT_NRSTOUT_SOC_IN)) {
            low += 50 * US;
        }
        if (n >= 0 && !(n & STAT_NRSTOUT_IN)) {
            mcu_fell = true;
        }
        qtest_clock_step(qts, 50 * US);
    }
    if (low < 100 * US || low > 350 * US) {
        b_note(" [nRSTOUT_SoC low for %d us, TI 200 us]", (int)(low / US));
    }
    CKT(!mcu_fell);
    pm_pin(qts, "nerr-soc", 0, 1);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, BUCK3_VOUT_1), 0x55);
    CKH(rdx(qts, INT_ESM) & ESM_SOC_RST, ESM_SOC_RST);
    b_ck_end(qts, "SLVUCI2A 5.3.4 ESM_SOC_ERROR: nRSTOUT_SoC low for 200 us, "
             "nRSTOUT and the rails untouched");
}

/* ------------------------------------------------------------------ */
/* Error handling (SLVSEA7B 8.4.1.3)                                    */

/*
 * B-PFSM-22.  SLVUCI2A 2.2: "If GPIO8 goes low, the PMIC reacts as if
 * SOC_PWR_ERROR has occurred causing a PDN state transition to MCU Only
 * mode"; Table 5-1 trigger 12 "GPIO8 Low": ACTIVE to MCU ONLY with
 * PWR_SOC_ERR (5.3.5, Figure 5-7 with I2C_7 low: BUCK12, GPIO6, BUCK3,
 * LDO3, BUCK4, GPIO9 off, "the MCU power group remains energized").  5.1
 * Pwr SoC Error: "The only active trigger is 'B'".
 * HW-VERIFY(board): the GPIO8 trigger is open once GPIO8_FSM_MASK is
 * written 0 with the pin high; TI: Table 4-8 gives the NVM value "Masked",
 * 2.2 describes the trigger as working after power-up, no text says which
 * sequence unmasks it; check: read 0x48:0x47 on the EVM in ACTIVE, then pull
 * MAIN_PWRGRP_IRQn low and read 0x82.
 */
static void test_gpio8_low_soc_error(void)
{
    QTestState *qts = pf_start();

    pm_gpio(qts, 8, 1);
    i2c_ret(qts, false, false);
    pm_wrm(qts, FSM_TRIG_MASK_2, 0x00, 0x3f);        /* GPIO8_FSM_MASK = 0 */
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    pm_gpio(qts, 8, 0);
    settle(qts);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(rails(qts) & (R_CORE | R_G6), R_MCU);
    CKH(rdx(qts, MISC_CTRL) & 0x1f, 0x19);
    /* trigger A is not active here: writing the NSLEEP bits 11 again
     * changes nothing; B (NSLEEP1 = 0) then A returns to ACTIVE
     * (SLVSEA7B 8.4.1.3.1) */
    pm_gpio(qts, 8, 1);
    nsleep(qts, 0x03);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    nsleep(qts, 0x02);
    nsleep(qts, 0x03);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    b_ck_end(qts, "SLVUCI2A 2.2 / Table 5-1 trigger 12 / 5.3.5: GPIO8 low is "
             "a SoC power error: MCU ONLY with the SoC rails off, left by "
             "trigger B then A");
}

/*
 * B-PFSM-23.  SLVUCI2A 2.2: "If GPIO10 goes low, the PMIC reacts as if an
 * MCU_PWR_ERROR has occurred and executes an orderly shutdown"; Table 5-1
 * trigger 2 "GPIO10 Low": TO_SAFE_ORDERLY to SAFE; note 1: "From the SAFE
 * state, the PFSM automatically transitions to ... SAFE_RECOVERY ... the
 * recovery counter is incremented"; SLVSEA7B 8.4.1.1 SAFE RECOVERY / Table
 * 8-17 "Recovery from Immediate and Orderly Shutdown" is an ON request:
 * with the cause gone and ENABLE high the device powers up again.
 * HW-VERIFY(board): GPIO10 low with GPIO10_FSM_MASK written 0 ends, after
 * the pin is high again, in ACTIVE with RECOV_CNT = 1; TI: SLVUCI2A Table
 * 4-8 gives GPIO10_FSM_MASK = masked as NVM value, the recovery timing is
 * not given; check: pull MCU_PWRGRP_IRQn low for 1 ms on the EVM, read
 * 0x48:0x83 after the restart.
 */
static void test_gpio10_low_orderly_shutdown(void)
{
    QTestState *qts = pf_start();
    int n = BOTH_RST;

    pm_gpio(qts, 10, 1);
    pm_wrm(qts, FSM_TRIG_MASK_3, 0x00, 0xfb);        /* GPIO10_FSM_MASK = 0 */
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    pm_gpio(qts, 10, 0);
    /* the shutdown: both resets fall within the sequence (Figure 5-3) */
    for (int k = 0; k < 40 && n != 0; k++) {
        qtest_clock_step(qts, 250 * US);
        n = nrst(qts);
        if (n < 0) {
            n = 0;                      /* no I2C in SAFE RECOVERY: off */
        }
    }
    CKH(n, 0);
    pm_gpio(qts, 10, 1);
    qtest_clock_step(qts, 3 * SEC);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 1);
    b_ck_end(qts, "SLVUCI2A 2.2 / Table 5-1 trigger 2: GPIO10 low is an "
             "orderly shutdown to SAFE RECOVERY; RECOV_CNT + 1 and restart");
}

/*
 * B-PFSM-24.  SLVSEA7B 8.3.2.2: "Writing a RESERVED value to the
 * LDOn_VSET[7:0] register bits causes a LDOn_OV_INT or LDOn_UV_INT
 * interrupt" (Table 8-4: 0x00-0x03 and 0x3B-0x3F are reserved for LDO1-3).
 * The interrupt shows in INT_LDO1_2, INT_LDO_VMON.LDO1_2_INT and
 * INT_TOP.LDO_VMON_INT (8.3.9).  LDO1 is taken out of its rail group first
 * (LDO1_GRP_SEL = 0, no group) so that no FSM trigger follows.
 */
static void test_ldo_reserved_vset(void)
{
    QTestState *qts = pf_start();

    pm_wrm(qts, RAIL_SEL_2, 0x00, 0xf3);             /* LDO1_GRP_SEL = 0 */
    pm_wr(qts, MASK_LDO1_2, 0x00);
    CKH(pm_rd(qts, INT_LDO1_2), 0x00);
    pm_wr(qts, LDO1_VOUT, 0x3f << 1);                /* reserved code */
    qtest_clock_step(qts, 10 * MS);
    CKT(rdx(qts, INT_LDO1_2) & 0x03);
    CKH(rdx(qts, INT_LDO_VMON) & 0x01, 0x01);
    CKH(rdx(qts, INT_TOP) & 0x02, 0x02);
    CKH(nrst(qts), BOTH_RST);
    pm_wr(qts, LDO1_VOUT, 0x38);
    qtest_clock_step(qts, 10 * MS);
    pm_wr(qts, INT_LDO1_2, 0x0f);
    CKH(rdx(qts, INT_LDO1_2) & 0x0f, 0x00);
    CKH(rdx(qts, INT_LDO_VMON) & 0x01, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.2.2: a reserved LDOn_VSET code raises "
             "LDOn_OV_INT or LDOn_UV_INT");
}

/*
 * B-PFSM-25.  SLVUCI2A 5.3.3 note: "If the recovery counter exceeds the
 * recovery count threshold the PMIC stays in the safe recovery state";
 * SLVSEA7B INT_MODERATE_ERR.RECOV_CNT_INT: "RECOV_CNT has reached the limit
 * (RECOV_CNT_THR)"; 8.4.1.3.1: "the device stays in the SAFE RECOVERY state
 * until VCCA voltage is below the VCCA_UVLO threshold and the device is
 * power cycled".  Threshold 1, two warm resets by the ESM_MCU.
 * HW-VERIFY(board): with RECOV_CNT_THR = 1 the second warm reset leaves the
 * resets low for good (I2C may or may not answer in SAFE RECOVERY) and a
 * machine reset is the power cycle that ends it; TI: 5.3.3 note as quoted,
 * silent on I2C access in SAFE RECOVERY; check: write 0x48:0x84 = 0x01 on
 * the EVM, hold MCU_SAFETY_ERRORn low twice with the ESM started.
 */
static void test_recov_cnt_threshold(void)
{
    QTestState *qts = pf_start();
    int n;

    pm_wrm(qts, RECOV_CNT_REG_2, 0x01, 0xf0);
    for (int k = 0; k < 2; k++) {
        esm_mcu(qts, 0x40, 1, 1);
        pm_pin(qts, "nerr-mcu", 0, 0);
        qtest_clock_step(qts, 20 * MS);
        pm_pin(qts, "nerr-mcu", 0, 1);
        settle(qts);
        if (k == 0) {
            CKH(nrst(qts), BOTH_RST);                /* 1 is not above 1 */
            CKH(rdx(qts, RECOV_CNT_REG_1) & 0x0f, 1);
        }
    }
    n = nrst(qts);
    CKT(n <= 0);                                     /* low, or no I2C */
    if (n == 0) {
        CKH(rails(qts) & R_CORE, 0);
        CKH(rdx(qts, INT_MODERATE_ERR) & 0x08, 0x08);
    }
    qtest_clock_step(qts, 5 * SEC);
    n = nrst(qts);
    CKT(n <= 0);
    qtest_system_reset(qts);                         /* the power cycle */
    bi2c_init(qts, BI2C_WKUP0);
    CKH(nrst(qts), BOTH_RST);
    b_ck_end(qts, "SLVUCI2A 5.3.3 note / SLVSEA7B 8.4.1.3.1: above "
             "RECOV_CNT_THR the device stays in SAFE RECOVERY until a power "
             "cycle");
}

/* ------------------------------------------------------------------ */
/* ENABLE / nPWRON, NSLEEP pins, external clock, nINT on the board      */

/*
 * B-PFSM-26.  SLVSEA7B NPWRON_CONF.ENABLE_POL "1h = Active low" (RTC
 * domain, 8.4.1.1.1): with the polarity inverted the high pin is the
 * inactive level, an OFF request (Table 8-19), and the low pin the ON
 * request.
 */
static void test_enable_pol(void)
{
    QTestState *qts = pf_start();

    pm_wrm(qts, NPWRON_CONF, 0x20, 0xdf);
    settle(qts);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    pm_pin(qts, "enable", 0, 0);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rails(qts) & R_CORE, R_CORE);
    CKH(rdx(qts, INT_STARTUP) & ST_ENABLE_INT, ST_ENABLE_INT);
    b_ck_end(qts, "SLVSEA7B NPWRON_CONF.ENABLE_POL = 1: ENABLE is active "
             "low");
}

/*
 * B-PFSM-27.  SLVSEA7B 8.4.1.2.4.3: "The input of nSLEEP1 pin and the state
 * of the NSLEEP1B register bit are combined to create the NSLEEP1 signal
 * through an OR function.  Similarly for the input of the nSLEEP2 pin and
 * the NSLEEP2B register bit" (SLVUCI2A Table 5-1 note 5).  GPIO8 is given
 * the function 4h = NSLEEP1, GPIO10 5h = NSLEEP2 (GPIOn_CONF).
 */
static void test_nsleep_pins(void)
{
    QTestState *qts = pf_start();

    i2c_ret(qts, false, false);
    pm_gpio(qts, 8, 1);
    pm_gpio(qts, 10, 1);
    pm_wrm(qts, GPIO_CONF(8), 0x80, 0x1e);
    pm_wrm(qts, GPIO_CONF(10), 0xa0, 0x1e);
    nsleep(qts, 0x00);                   /* bits 0, pins 1: still ACTIVE */
    CKH(nrst(qts), BOTH_RST);
    pm_gpio(qts, 8, 0);                  /* NSLEEP1 = 0: MCU ONLY */
    settle(qts);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    nsleep(qts, 0x01);                   /* the bit makes it 1 again */
    CKH(nrst(qts), BOTH_RST);
    nsleep(qts, 0x00);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    pm_gpio(qts, 10, 0);                 /* NSLEEP2 = 0: retention */
    settle(qts);
    CKH(nrst(qts), 0);
    pm_gpio(qts, 10, 1);
    pm_gpio(qts, 8, 1);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    b_ck_end(qts, "SLVSEA7B 8.4.1.2.4.3: NSLEEPn = nSLEEPn pin OR NSLEEPnB "
             "bit");
}

/*
 * B-PFSM-28.  nPWRON push-button mode, NPWRON_SEL = 1h (SLVSEA7B
 * 8.4.1.2.4.1/2, Tables 8-17, 8-19): "The long press key event occurs when
 * the nPWRON pin stays low for longer than tLPK_TIME [8 s] while the device
 * is in a mission state" = OFF request, NPWRON_LONG_INT; "The short button
 * press detection occurs when an falling edge is detected at the nPWRON
 * pin" (50 ms debounce) = ON request, NPWRON_START_INT.  Both interrupts
 * are masked in this NVM (MASK_STARTUP 0x11, MASK_MODERATE_ERR 0x30) and
 * are unmasked first; "When the NPWRON_START_MASK bit is set to '1', the
 * device does no longer react to the changing state of the pin".
 */
static void test_npwron_button(void)
{
    QTestState *qts = pf_start();

    pm_wrm(qts, MASK_STARTUP, 0x00, 0xfe);
    pm_wrm(qts, MASK_MODERATE, 0x00, 0xdf);
    pm_wrm(qts, NPWRON_CONF, 0x40, 0x3f);            /* NPWRON */
    settle(qts);
    pm_wr(qts, INT_STARTUP, 0x03);
    CKH(nrst(qts), BOTH_RST);
    pm_pin(qts, "enable", 0, 0);                     /* press and hold */
    qtest_clock_step(qts, 7 * SEC);
    CKH(nrst(qts), BOTH_RST);                        /* not yet 8 s */
    qtest_clock_step(qts, 2 * SEC);
    CKH(nrst(qts), 0);
    CKH(rails(qts) & R_CORE, 0);
    CKH(rdx(qts, INT_MODERATE_ERR) & 0x20, 0x20);
    pm_pin(qts, "enable", 0, 1);                     /* release */
    settle(qts);
    CKH(nrst(qts), 0);                               /* a release is no ON */
    pm_wr(qts, INT_MODERATE_ERR, 0x20);
    pm_wr(qts, INT_STARTUP, 0x03);
    pm_pin(qts, "enable", 0, 0);                     /* short press */
    qtest_clock_step(qts, 100 * MS);
    pm_pin(qts, "enable", 0, 1);
    settle(qts);
    CKH(nrst(qts), BOTH_RST);
    CKH(rdx(qts, INT_STARTUP) & 0x01, 0x01);
    b_ck_end(qts, "SLVSEA7B 8.4.1.2.4.1/2: nPWRON long press (8 s) is the "
             "OFF request with NPWRON_LONG_INT, a short press the ON request "
             "with NPWRON_START_INT");
}

/*
 * B-PFSM-29.  SLVSEA7B 8.3.2.1.10: "The EXT_CLK_INT interrupt is generated
 * in case the external clock is expected (SEL_EXT_CLK = 1), but it is not
 * available"; INT_MISC.EXT_CLK_INT "Internal clock is automatically taken
 * into use", STAT_MISC.EXT_CLK_STAT; masked in this NVM (MASK_MISC 0x02).
 * No clock is applied to SYNCCLKIN (GPIO10) in the machine.
 */
static void test_ext_clk(void)
{
    QTestState *qts = pf_start();

    pm_wr(qts, INT_MISC, 0x0b);
    CKH(pm_rd(qts, INT_MISC) & 0x02, 0x00);
    pm_wrm(qts, MASK_MISC, 0x00, 0xfd);
    pm_wrm(qts, GPIO_CONF(10), 0x20, 0x1e);          /* SYNCCLKIN */
    pm_wrm(qts, MISC_CTRL, 0x20, 0xdf);              /* SEL_EXT_CLK */
    qtest_clock_step(qts, 50 * MS);
    CKH(pm_rd(qts, INT_MISC) & 0x02, 0x02);
    CKH(pm_rd(qts, STAT_MISC) & 0x02, 0x02);
    CKH(pm_rd(qts, INT_TOP) & TOP_MISC, TOP_MISC);
    CKH(nrst(qts), BOTH_RST);                        /* a warning only */
    pm_wrm(qts, MISC_CTRL, 0x00, 0xdf);
    qtest_clock_step(qts, 50 * MS);
    pm_wr(qts, INT_MISC, 0x02);
    CKH(pm_rd(qts, INT_MISC) & 0x02, 0x00);
    CKH(pm_rd(qts, STAT_MISC) & 0x02, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.2.1.10: SEL_EXT_CLK = 1 without a clock on "
             "SYNCCLKIN raises EXT_CLK_INT and EXT_CLK_STAT");
}

/*
 * B-PFSM-30.  The PMIC's nINT reaches the SoC at WKUP_GPIO0_39: TI's device
 * tree pmic@48 "interrupt-parent = <&wkup_gpio0>; interrupts = <39
 * IRQ_TYPE_EDGE_FALLING>" (pin G33, pmic_irq_pins_default); SLVUCI2A Table
 * 2-5 nINT = H_MCU_INTn.  The pin is read in the GPIO module's IN_DATA
 * register of pins 32-63 (gpio@42110000, TRM SPRUJ52E 12.2.4; Linux
 * gpio-davinci.c struct davinci_gpio_regs: 0x10 + 0x28 x bank, in_data at
 * +0x10): low while an unmasked PMIC interrupt pends, high when cleared.
 */
static void test_nint_wkup_gpio39(void)
{
    QTestState *qts = pf_start();
    const uint64_t in23 = 0x42110000ull + 0x10 + 0x28 + 0x10;
    uint32_t idle, pend, cleared;

    b_psc_on(qts, B_WKUP_PSC0, 0, 0);
    pm_gpio(qts, 10, 1);
    pm_wrm(qts, MASK_GPIO9_11, 0x00, (uint8_t)~0x12);
    pm_clear_ints(qts);
    idle = qtest_readl(qts, in23) & (1u << 7);
    pm_gpio(qts, 10, 0);
    qtest_clock_step(qts, 1 * MS);
    CKT(pm_rd(qts, INT_GPIO) & 0x0f);
    pend = qtest_readl(qts, in23) & (1u << 7);
    pm_clear_ints(qts);
    cleared = qtest_readl(qts, in23) & (1u << 7);
    CKH(idle, 1u << 7);
    CKH(pend, 0);
    CKH(cleared, 1u << 7);
    b_ck_end(qts, "TI dts pmic@48: nINT is wired to WKUP_GPIO0_39, active "
             "low");
}

/*
 * B-PFSM-31.  EN_DRV through the states: SLVSEA7B 8.4.1.1 "While the device
 * is in one of the Hardware Device Powers states, the ENABLE_DRV bit
 * remains low"; SLVUCI2A 5.1 STANDBY "EN_DRV is forced low", Retention
 * "ENABLE_DRV bit is cleared by the device in this state"; 5.3.8 "After the
 * TO_ACTIVE sequence the MCU is responsible for managing the EN_DRV": back
 * in ACTIVE the bit stays 0 until the MCU sets it again.
 */
static void test_enable_drv_states(void)
{
    QTestState *qts = pf_start();

    wd_off(qts);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, STAT_EN_DRV_IN);
    i2c_ret(qts, true, true);
    nsleep(qts, 0x00);                               /* retention */
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(rdx(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, 0);
    nsleep(qts, 0x03);
    CKH(nrst(qts), BOTH_RST);
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 0);
    wd_off(qts);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(rdx(qts, ENABLE_DRV_REG) & 1, 1);
    CKH(rdx(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, STAT_EN_DRV_IN);
    b_ck_end(qts, "SLVUCI2A 5.1/5.3.8: ENABLE_DRV is cleared in RETENTION "
             "and stays 0 in ACTIVE until the MCU sets it again");
}

/* ------------------------------------------------------------------ */
/* ESM (SLVSEA7B 8.3.12)                                                */

/*
 * B-ESM-1.  ESM_SoC in PWM mode (8.3.12.1.2, ESM_SOC_MODE = 1): the same
 * rules as the ESM_MCU on nERR_SoC with the ESM_SOC_* registers: pin high
 * at the start and no falling edge within tHIGH_MAX_TH = 15 us x (HMAX + 1)
 * is a bad event (+2), "Each time the signal further exceeds the maximum
 * threshold, the ESM detects a bad event"; a good period -1; above
 * ESM_SOC_ERR_CNT_TH the error handling starts (ESM_SOC_PIN_INT); "The
 * device clears each ESM error counter when ESM_x_START=0".
 */
static void test_esm_soc_pwm(void)
{
    QTestState *qts = pf_start();
    int c2;

    pm_pin(qts, "nerr-soc", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_SOC_DELAY1, 0xff);
    pm_wr(qts, ESM_SOC_DELAY2, 0xff);
    pm_wr(qts, ESM_SOC_HMAX, 199);                   /* 3.0 ms */
    pm_wr(qts, ESM_SOC_HMIN, 65);                    /* 0.99 ms */
    pm_wr(qts, ESM_SOC_LMAX, 199);
    pm_wr(qts, ESM_SOC_LMIN, 65);
    pm_wr(qts, ESM_SOC_MODE, 0xc0 | 5);              /* PWM, EN, TH = 5 */
    pm_wr(qts, MASK_ESM, 0x38);
    pm_wr(qts, ESM_SOC_START_REG, 0x01);
    CKH(pm_rd(qts, ESM_SOC_ERR_CNT), 0);
    qtest_clock_step(qts, 3500 * US);
    CKH(pm_rd(qts, ESM_SOC_ERR_CNT), 2);
    CKH(pm_rd(qts, INT_ESM), 0x00);
    qtest_clock_step(qts, 3 * MS);
    c2 = pm_rd(qts, ESM_SOC_ERR_CNT);
    CKH(c2, 4);
    for (int k = 0; k < 3; k++) {
        pm_pin(qts, "nerr-soc", 0, 0);
        qtest_clock_step(qts, 2 * MS);
        pm_pin(qts, "nerr-soc", 0, 1);
        qtest_clock_step(qts, 2 * MS);
    }
    CKT(pm_rd(qts, ESM_SOC_ERR_CNT) < c2);
    qtest_clock_step(qts, 14 * MS);
    CKT(pm_rd(qts, ESM_SOC_ERR_CNT) > 5);
    CKH(pm_rd(qts, INT_ESM) & ESM_SOC_PIN, ESM_SOC_PIN);
    CKH(pm_rd(qts, ESM_MCU_ERR_CNT_REG), 0);         /* the other ESM */
    pm_wr(qts, ESM_SOC_START_REG, 0x00);
    CKH(pm_rd(qts, ESM_SOC_ERR_CNT), 0);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1.2: ESM_SoC PWM mode error counter");
}

/*
 * B-ESM-2.  ESM_MCU PWM mode, the other bad events (8.3.12.1.2.1) and the
 * start with the pin low (8.3.12.1.2.3 scenario 1): pin low at the start
 * and no rising edge within tLOW_MAX_TH: bad event (+2); "A high-pulse
 * time-duration which is shorter than the minimum high-pulse
 * time-threshold" and a low pulse shorter than tLOW_MIN_TH: bad events.
 */
static void test_esm_mcu_pwm_bad_events(void)
{
    QTestState *qts = pf_start();
    int c;

    pm_pin(qts, "nerr-mcu", 0, 0);                   /* low at the start */
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_MCU_DELAY1_REG, 0xff);
    pm_wr(qts, ESM_MCU_DELAY2_REG, 0xff);
    pm_wr(qts, ESM_MCU_HMAX_REG, 199);
    pm_wr(qts, ESM_MCU_HMIN_REG, 65);
    pm_wr(qts, ESM_MCU_LMAX_REG, 199);
    pm_wr(qts, ESM_MCU_LMIN_REG, 65);
    pm_wr(qts, ESM_MCU_MODE_CFG, 0xc0 | 15);         /* PWM, EN, TH = 15 */
    pm_wr(qts, MASK_ESM, 0x07);
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
    qtest_clock_step(qts, 3500 * US);                /* LMAX exceeded once */
    CKH(pm_rd(qts, ESM_MCU_ERR_CNT_REG), 2);
    /* one good period brings it to 1 */
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 2 * MS);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 2 * MS);
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 2 * MS);
    c = pm_rd(qts, ESM_MCU_ERR_CNT_REG);
    CKT(c <= 1);
    /* a high pulse of 0.3 ms (< HMIN 0.99 ms), counted from here */
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 2 * MS);
    c = pm_rd(qts, ESM_MCU_ERR_CNT_REG);
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 300 * US);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 2 * MS);
    CKT(pm_rd(qts, ESM_MCU_ERR_CNT_REG) >= c + 1);
    /* a low pulse of 0.3 ms (< LMIN) */
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 2 * MS);
    c = pm_rd(qts, ESM_MCU_ERR_CNT_REG);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 300 * US);
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 2 * MS);
    CKT(pm_rd(qts, ESM_MCU_ERR_CNT_REG) >= c + 1);
    CKH(pm_rd(qts, INT_ESM), 0x00);                  /* below TH 15 */
    b_ck_end(qts, "SLVSEA7B 8.3.12.1.2.1/8.3.12.1.2.3: PWM bad events for a "
             "low start beyond LMAX and for pulses shorter than HMIN/LMIN");
}

/*
 * B-ESM-3.  8.3.12.1 step 4: at the end of delay-1 "the ESM clears the
 * ENABLE_DRV bit if bit ESM_MCU_ENDRV=1"; ESM_MCU_MODE_CFG.ESM_MCU_ENDRV
 * "0h = ENABLE_DRV not cleared when ESM_MCU_FAIL_INT=1".  Both settings.
 */
static void test_esm_endrv(void)
{
    for (int endrv = 0; endrv < 2; endrv++) {
        QTestState *qts = pf_start();
        int before, after;

        wd_off(qts);
        esm_mcu(qts, 0x40 | (endrv ? 0x20 : 0), 5, 100);
        pm_wr(qts, ENABLE_DRV_REG, 0x01);
        before = pm_rd(qts, ENABLE_DRV_REG) & 1;
        pm_pin(qts, "nerr-mcu", 0, 0);
        qtest_clock_step(qts, 5 * MS);               /* inside delay-1 */
        CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
        qtest_clock_step(qts, 8 * MS);               /* 13 ms > 10.24 ms */
        after = pm_rd(qts, ENABLE_DRV_REG) & 1;
        CKH(pm_rd(qts, INT_ESM) & ESM_MCU_FAIL, ESM_MCU_FAIL);
        if (before != 1 || after != (endrv ? 0 : 1)) {
            b_note(" [ESM_MCU_ENDRV=%d: ENABLE_DRV %d before, %d after "
                   "delay-1, TI 1 and %d]", endrv, before, after,
                   endrv ? 0 : 1);
        }
        CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN,
            endrv ? 0 : STAT_EN_DRV_IN);
        b_ck_end(qts, "SLVSEA7B 8.3.12.1 step 4: ENABLE_DRV cleared at the "
                 "end of delay-1 only with ESM_MCU_ENDRV = 1");
    }
}

/*
 * B-ESM-4.  8.3.12: "The MCU can set the ENABLE_DRV bit only when the MCU
 * has either started or disabled the ESM"; ESM_MCU_MODE_CFG.ESM_MCU_EN "1h
 * = ESM_MCU enabled.  MCU can set ENABLE_DRV bit to 1 if: bit
 * ESM_MCU_START=1, and (ESM_MCU_FAIL_INT=0 or ESM_MCU_ENDRV=0), and
 * ESM_MCU_RST_INT=0, and all other interrupt bits are cleared".
 */
static void test_esm_enable_drv_gate(void)
{
    QTestState *qts = pf_start();

    wd_off(qts);
    pm_pin(qts, "nerr-mcu", 0, 1);
    pm_wr(qts, ESM_MCU_DELAY1_REG, 5);
    pm_wr(qts, ESM_MCU_DELAY2_REG, 200);
    pm_wr(qts, ESM_MCU_MODE_CFG, 0x60);              /* EN, ENDRV */
    pm_wr(qts, MASK_ESM, 0x07);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);                /* enabled, not started */
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 13 * MS);                  /* FAIL_INT, ENDRV */
    CKH(pm_rd(qts, INT_ESM) & ESM_MCU_FAIL, ESM_MCU_FAIL);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);                /* refused */
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    b_ck_end(qts, "SLVSEA7B ESM_MCU_MODE_CFG.ESM_MCU_EN: ENABLE_DRV can be "
             "set only with the enabled ESM started and no FAIL_INT");
}

/*
 * B-ESM-5.  8.3.12.1 step 7: "If the ESM-error is no longer present and the
 * MCU has cleared the related interrupt bits ... before the delay-2 timer
 * elapses, the device releases the nINT pin, the ESM resets the delay-1 and
 * delay-2 timers and continues to monitor its input pin" (ESM_MCU_PIN_INT
 * and ESM_MCU_FAIL_INT): no reset follows; a new error starts at delay-1.
 */
static void test_esm_delay2_recover(void)
{
    QTestState *qts = pf_start();

    esm_mcu(qts, 0x40, 5, 5);                        /* 10.24 ms each */
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 13 * MS);                  /* inside delay-2 */
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN | ESM_MCU_FAIL);
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 1 * MS);
    pm_wr(qts, INT_ESM, ESM_MCU_PIN | ESM_MCU_FAIL);
    CKH(pm_rd(qts, INT_ESM), 0x00);
    qtest_clock_step(qts, 40 * MS);
    CKH(pm_rd(qts, INT_ESM), 0x00);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 1);
    CKH(pm_rd(qts, RECOV_CNT_REG_1) & 0x0f, 0);
    CKH(nrst(qts), BOTH_RST);
    pm_pin(qts, "nerr-mcu", 0, 0);                   /* a fresh delay-1 */
    qtest_clock_step(qts, 8 * MS);
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 step 7: recovery inside delay-2 by pin "
             "high and PIN_INT + FAIL_INT cleared");
}

/*
 * B-ESM-6.  8.3.12.1 step 6b: "If ESM_MCU_FAIL_MASK = 0, the device sets
 * interrupt bit ESM_MCU_FAIL_INT" at the start of delay-2: with the mask
 * set the bit stays 0 through delay-2 while the procedure runs on to the
 * reset (step 8, ESM_MCU_RST_INT, ESM_MCU_START cleared).
 */
static void test_esm_fail_mask(void)
{
    QTestState *qts = pf_start();

    esm_mcu(qts, 0x40, 5, 5);
    pm_wr(qts, ESM_MCU_START_REG, 0x00);
    pm_wr(qts, MASK_ESM, 0x17);                      /* ESM_MCU_FAIL_MASK */
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 13 * MS);
    CKH(pm_rd(qts, INT_ESM) & (ESM_MCU_PIN | ESM_MCU_FAIL), ESM_MCU_PIN);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 1);
    qtest_clock_step(qts, 12 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(rdx(qts, INT_ESM) & ESM_MCU_RST, ESM_MCU_RST);
    CKH(rdx(qts, ESM_MCU_START_REG) & 1, 0);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 step 6b: ESM_MCU_FAIL_MASK suppresses "
             "FAIL_INT during delay-2, not the reset");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(name, fn) qtest_add_func("/board-indep/pmic/" name, fn)
    T("pfsm/active-rails", test_active_rails);
    T("pfsm/gpio9-en-3v3-vio", test_gpio9_en_3v3_vio);
    T("pfsm/mcu-only-no-ddr", test_mcu_only_no_ddr);
    T("pfsm/mcu-only-ddr", test_mcu_only_ddr);
    T("pfsm/retention-plain", test_retention_plain);
    T("pfsm/retention-ddr-gpio", test_retention_ddr_gpio);
    T("pfsm/retention-from-mcu-only", test_retention_from_mcu_only);
    T("pfsm/retention-wkup1", test_retention_wkup1);
    T("pfsm/retention-rtc-timer", test_retention_rtc_timer);
    T("pfsm/standby-rails", test_standby_rails);
    T("pfsm/standby-wkup2", test_standby_wkup2);
    T("pfsm/standby-rtc-wake", test_standby_rtc_wake);
    T("pfsm/lp-standby-rtc-wake", test_lp_standby_rtc_wake);
    T("pfsm/lp-standby-wkup2", test_lp_standby_wkup2);
    T("pfsm/i2c0-needs-nsleep-mask", test_i2c0_needs_nsleep_mask);
    T("pfsm/to-active-timing", test_to_active_timing);
    T("pfsm/to-standby-timing", test_to_standby_timing);
    T("pfsm/warm-reset-active", test_warm_reset_active);
    T("pfsm/warm-reset-mcu-only", test_warm_reset_mcu_only);
    T("pfsm/warm-reset-wdog", test_warm_reset_wdog);
    T("pfsm/esm-soc-error-pulse", test_esm_soc_error_pulse);
    T("pfsm/gpio8-low-soc-error", test_gpio8_low_soc_error);
    T("pfsm/gpio10-low-orderly-shutdown", test_gpio10_low_orderly_shutdown);
    T("pfsm/ldo-reserved-vset", test_ldo_reserved_vset);
    T("pfsm/recov-cnt-threshold", test_recov_cnt_threshold);
    T("pfsm/enable-pol", test_enable_pol);
    T("pfsm/nsleep-pins", test_nsleep_pins);
    T("pfsm/npwron-button", test_npwron_button);
    T("pfsm/ext-clk", test_ext_clk);
    T("pfsm/nint-wkup-gpio39", test_nint_wkup_gpio39);
    T("pfsm/enable-drv-states", test_enable_drv_states);
    T("esm/soc-pwm", test_esm_soc_pwm);
    T("esm/mcu-pwm-bad-events", test_esm_mcu_pwm_bad_events);
    T("esm/endrv", test_esm_endrv);
    T("esm/enable-drv-gate", test_esm_enable_drv_gate);
    T("esm/delay2-recover", test_esm_delay2_recover);
    T("esm/fail-mask", test_esm_fail_mask);
#undef T
    return g_test_run();
}
