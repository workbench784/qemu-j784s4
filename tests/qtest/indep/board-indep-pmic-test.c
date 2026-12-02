/*
 * Independent tests for the board devices, part 3: the TPS6594-Q1
 * PMIC: registers, pages, lock, interrupts, GPIOs, mission states, ESM,
 * RTC.  The watchdog and the I2C CRC are in board-indep-pmic-wd-test.c.
 *
 * Sources and the black-box pin names: board-indep-pmic.h.
 *
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "board-indep-pmic.h"

/* ------------------------------------------------------------------ */
/* nINT as the machine shows it.  qtest reports only changes of an
 * intercepted line, so one GPIO10 event and its clear bring the observed
 * level in step; "idle" is the level with nothing pending. */

static bool nint_idle;

static void nint_prime(QTestState *qts)
{
    qtest_irq_intercept_out_named(qts, PMIC, "nint");
    pm_wd_find(qts);
    pm_gpio(qts, 10, 0);
    pm_wrm(qts, MASK_GPIO9_11, 0x00, (uint8_t)~0x12);  /* GPIO10 rise+fall */
    pm_clear_ints(qts);
    pm_gpio(qts, 10, 1);
    pm_clear_ints(qts);
    pm_gpio(qts, 10, 0);
    pm_clear_ints(qts);
    nint_idle = qtest_get_irq(qts, 0);
}

static bool nint_active(QTestState *qts)
{
    return qtest_get_irq(qts, 0) != nint_idle;
}

/* ------------------------------------------------------------------ */
/* Registers                                                           */

/*
 * B-PMIC-1.  SLVUCI2A Table 4-2: DEV_REV 0x82, NVM_CODE_1 (TI_NVM_ID)
 * 0x3A, NVM_CODE_2 (TI_NVM_REV) 0x5; SLVSEA7B 8.7.1.1-3: "This register
 * can be programmed only by the manufacturer."
 * HW-VERIFY(board): an I2C write to DEV_REV/NVM_CODE_1/2 changes nothing;
 * TI: SLVSEA7B 8.7.1.1 types the field R/W and adds "can be programmed only
 * by the manufacturer"; check: i2cset 0x48 reg 1 on the EVM, read back.
 */
static void test_ids(void)
{
    QTestState *qts = pm_start();

    CKH(pm_rd(qts, DEV_REV), 0x82);
    CKH(pm_rd(qts, NVM_CODE_1), 0x3a);
    CKH(pm_rd(qts, NVM_CODE_2), 0x05);
    pm_wr(qts, DEV_REV, 0x00);
    pm_wr(qts, NVM_CODE_1, 0xff);
    pm_wr(qts, NVM_CODE_2, 0xff);
    CKH(pm_rd(qts, DEV_REV), 0x82);
    CKH(pm_rd(qts, NVM_CODE_1), 0x3a);
    CKH(pm_rd(qts, NVM_CODE_2), 0x05);
    b_ck_end(qts, "SLVUCI2A Table 4-2 ids 0x82/0x3A/0x05, manufacturer-only");
}

/*
 * B-PMIC-2.  The NVM defaults of the TPS6594133A-Q1 (SLVUCI2A chapter 4)
 * in registers no power sequence touches: BUCK/LDO voltages, limits and
 * PG windows (Tables 4-3/4-4/4-5), GPIO configuration (Table 4-6), rail
 * groups and FSM triggers (Table 4-7), masks (Table 4-8), PGOOD (4-9),
 * miscellaneous (Table 4-10).
 */
static void test_nvm_defaults(void)
{
    QTestState *qts = pm_start();
    static const struct { uint8_t reg, val; const char *n; } t[] = {
        { 0x05, 0x2c, "BUCK1_CONF" }, { 0x07, 0x2c, "BUCK2_CONF" },
        { 0x09, 0x2c, "BUCK3_CONF" }, { 0x0b, 0x2b, "BUCK4_CONF" },
        { 0x0d, 0x1c, "BUCK5_CONF" },
        { 0x0e, 0x73, "BUCK1_VOUT_1" }, { 0x0f, 0x73, "BUCK1_VOUT_2" },
        { 0x10, 0x73, "BUCK2_VOUT_1" }, { 0x11, 0x73, "BUCK2_VOUT_2" },
        { 0x12, 0x41, "BUCK3_VOUT_1" }, { 0x13, 0x41, "BUCK3_VOUT_2" },
        { 0x14, 0xb2, "BUCK4_VOUT_1" }, { 0x15, 0xb2, "BUCK4_VOUT_2" },
        { 0x16, 0x41, "BUCK5_VOUT_1" }, { 0x17, 0x41, "BUCK5_VOUT_2" },
        { 0x18, 0x1b, "BUCK1_PG_WINDOW" }, { 0x19, 0x1b, "BUCK2_PG_WINDOW" },
        { 0x1a, 0x1b, "BUCK3_PG_WINDOW" }, { 0x1b, 0x1b, "BUCK4_PG_WINDOW" },
        { 0x1c, 0x1b, "BUCK5_PG_WINDOW" },
        { 0x23, 0x38, "LDO1_VOUT" }, { 0x24, 0x74, "LDO2_VOUT" },
        { 0x25, 0x10, "LDO3_VOUT" }, { 0x26, 0x38, "LDO4_VOUT" },
        { 0x27, 0x1b, "LDO1_PG_WINDOW" }, { 0x28, 0x3f, "LDO2_PG_WINDOW" },
        { 0x29, 0x1b, "LDO3_PG_WINDOW" }, { 0x2a, 0x1b, "LDO4_PG_WINDOW" },
        { 0x2c, 0x7f, "VCCA_PG_WINDOW" },
        { 0x31, 0x20, "GPIO1_CONF" }, { 0x32, 0x40, "GPIO2_CONF" },
        { 0x33, 0x50, "GPIO3_CONF" }, { 0x34, 0xd0, "GPIO4_CONF" },
        { 0x35, 0x01, "GPIO5_CONF" }, { 0x36, 0x03, "GPIO6_CONF" },
        { 0x37, 0x30, "GPIO7_CONF" }, { 0x38, 0x18, "GPIO8_CONF" },
        /* GPIO9_CONF is not in this list: SLVUCI2A Table 7-1 "GPIO9 starts
         * as an input to set WD_PWRHOLD bit, then changes to an output", so
         * the NVM value 0x48 of Table 4-6 is not what reads after power-up;
         * see B-PFSM-2 in board-indep-pmic-pfsm-test.c. */
        { 0x3a, 0x10, "GPIO10_CONF" },
        { 0x3b, 0x43, "GPIO11_CONF" }, { 0x3c, 0x01, "NPWRON_CONF" },
        { 0x41, 0xa5, "RAIL_SEL_1" }, { 0x42, 0x95, "RAIL_SEL_2" },
        { 0x43, 0x05, "RAIL_SEL_3" },
        { 0x44, 0x1a, "FSM_TRIG_SEL_1" }, { 0x45, 0x01, "FSM_TRIG_SEL_2" },
        { 0x46, 0x55, "FSM_TRIG_MASK_1" }, { 0x47, 0x55, "FSM_TRIG_MASK_2" },
        { 0x48, 0x1d, "FSM_TRIG_MASK_3" },
        { 0x49, 0x00, "MASK_BUCK1_2" }, { 0x4a, 0x00, "MASK_BUCK3_4" },
        { 0x4b, 0x00, "MASK_BUCK5" }, { 0x4c, 0x00, "MASK_LDO1_2" },
        { 0x4d, 0x00, "MASK_LDO3_4" }, { 0x4e, 0x00, "MASK_VMON" },
        { 0x4f, 0xff, "MASK_GPIO1_8_FALL" },
        { 0x50, 0xff, "MASK_GPIO1_8_RISE" },
        { 0x52, 0x11, "MASK_STARTUP" }, { 0x53, 0x02, "MASK_MISC" },
        { 0x54, 0x30, "MASK_MODERATE_ERR" }, { 0x56, 0x00, "MASK_FSM_ERR" },
        { 0x57, 0x00, "MASK_COMM_ERR" }, { 0x58, 0x00, "MASK_READBACK_ERR" },
        { 0x59, 0x00, "MASK_ESM" },
        { 0x78, 0x00, "PGOOD_SEL_1" }, { 0x79, 0x00, "PGOOD_SEL_2" },
        { 0x7a, 0x00, "PGOOD_SEL_3" }, { 0x7b, 0x00, "PGOOD_SEL_4" },
        { 0x7c, 0x00, "PLL_CTRL" }, { 0x7d, 0x00, "CONFIG_1" },
        { 0x7e, 0x00, "CONFIG_2" }, { 0x84, 0x0f, "RECOV_CNT_REG_2" },
        { 0x87, 0x00, "BUCK_RESET_REG" }, { 0x8a, 0x1f, "FREQ_SEL" },
        { 0x8b, 0x0b, "FSM_STEP_SIZE" },
        { 0x8c, 0xff, "LDO_RV_TIMEOUT_REG_1" },
        { 0x8d, 0xff, "LDO_RV_TIMEOUT_REG_2" },
        { 0x8e, 0x00, "USER_SPARE_REGS" },
        { 0x8f, 0x00, "ESM_MCU_START_REG" }, { 0x92, 0x00, "ESM_MCU_MODE_CFG" },
        { 0x98, 0x00, "ESM_SOC_START_REG" }, { 0x9b, 0x00, "ESM_SOC_MODE_CFG" },
        { 0xa7, 0x00, "CUSTOMER_NVM_ID_REG" },
        { 0xcd, 0x2d, "PFSM_DELAY_REG_1" }, { 0xce, 0x9d, "PFSM_DELAY_REG_2" },
        { 0xcf, 0x00, "PFSM_DELAY_REG_3" }, { 0xd0, 0x00, "PFSM_DELAY_REG_4" },
        { 0xca, 0x00, "SCRATCH_PAD_REG_2" }, { 0xcb, 0x00, "SCRATCH_PAD_REG_3" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v = pm_rd(qts, t[i].reg);
        if (v != t[i].val) {
            b_note(" %s(0x%02x)=0x%02x, TI 0x%02x", t[i].n, t[i].reg, v,
                   t[i].val);
        }
    }
    /* MASK_GPIO9_11: every edge masked but GPIO10 falling (Table 4-8) */
    CKH(pm_rd(qts, MASK_GPIO9_11) & 0x3e, 0x3c);
    /* RTC_CTRL_2: STARTUP_DEST 3 = ACTIVE, LP_STANDBY_SEL 0, XTAL_EN 0 */
    CKH(pm_rd(qts, RTC_CTRL_2) & 0x7f, 0x60);
    b_ck_end(qts, "SLVUCI2A chapter 4 NVM defaults");
}

/*
 * B-PMIC-3.  R/W registers store what is written (8.7.1): voltages, PG
 * windows, masks, scratch pads, user spare bits, ESM configuration (while
 * not started), compensation.
 */
static void test_rw_registers(void)
{
    QTestState *qts = pm_start();
    static const struct { uint8_t reg, mask; const char *n; } t[] = {
        { 0x0f, 0xff, "BUCK1_VOUT_2" }, { 0x11, 0xff, "BUCK2_VOUT_2" },
        { 0x13, 0xff, "BUCK3_VOUT_2" }, { 0x15, 0xff, "BUCK4_VOUT_2" },
        { 0x17, 0xff, "BUCK5_VOUT_2" },
        { 0x18, 0x3f, "BUCK1_PG_WINDOW" }, { 0x27, 0x3f, "LDO1_PG_WINDOW" },
        { 0x49, 0xbb, "MASK_BUCK1_2" }, { 0x4a, 0xbb, "MASK_BUCK3_4" },
        { 0x4b, 0x0b, "MASK_BUCK5" }, { 0x4c, 0xbb, "MASK_LDO1_2" },
        { 0x4d, 0xbb, "MASK_LDO3_4" }, { 0x4e, 0x03, "MASK_VMON" },
        { 0x4f, 0xff, "MASK_GPIO1_8_FALL" }, { 0x50, 0xff, "MASK_GPIO1_8_RISE" },
        { 0x51, 0x3f, "MASK_GPIO9_11" }, { 0x53, 0x0b, "MASK_MISC" },
        { 0x59, 0x3f, "MASK_ESM" },
        { 0x78, 0xff, "PGOOD_SEL_1" }, { 0x7a, 0xff, "PGOOD_SEL_3" },
        { 0x8e, 0x0f, "USER_SPARE_REGS" },
        { 0x90, 0xff, "ESM_MCU_DELAY1_REG" }, { 0x91, 0xff, "ESM_MCU_DELAY2_REG" },
        { 0x93, 0xff, "ESM_MCU_HMAX_REG" }, { 0x94, 0xff, "ESM_MCU_HMIN_REG" },
        { 0x95, 0xff, "ESM_MCU_LMAX_REG" }, { 0x96, 0xff, "ESM_MCU_LMIN_REG" },
        { 0x99, 0xff, "ESM_SOC_DELAY1_REG" }, { 0x9a, 0xff, "ESM_SOC_DELAY2_REG" },
        { 0x9c, 0xff, "ESM_SOC_HMAX_REG" }, { 0x9f, 0xff, "ESM_SOC_LMIN_REG" },
        { 0xa7, 0xff, "CUSTOMER_NVM_ID_REG" },
        { 0xbc, 0x7f, "ALARM_SECONDS" }, { 0xbd, 0x7f, "ALARM_MINUTES" },
        { 0xbe, 0xbf, "ALARM_HOURS" }, { 0xbf, 0x3f, "ALARM_DAYS" },
        { 0xc0, 0x1f, "ALARM_MONTHS" }, { 0xc1, 0xff, "ALARM_YEARS" },
        { 0xc6, 0xff, "RTC_COMP_LSB" }, { 0xc7, 0xff, "RTC_COMP_MSB" },
        { 0xca, 0xff, "SCRATCH_PAD_REG_2" }, { 0xcb, 0xff, "SCRATCH_PAD_REG_3" },
    };
    static const uint8_t pat[] = { 0xa5, 0x5a, 0xff, 0x00 };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v0 = pm_rd(qts, t[i].reg);

        for (size_t k = 0; k < ARRAY_SIZE(pat); k++) {
            uint8_t w = pat[k] & t[i].mask;   /* reserved bits stay 0 */
            int v;

            pm_wr(qts, t[i].reg, w);
            v = pm_rd(qts, t[i].reg);
            if (v != w) {
                b_note(" %s(0x%02x) wrote 0x%02x reads 0x%02x", t[i].n,
                       t[i].reg, w, v);
            }
        }
        pm_wr(qts, t[i].reg, v0);
    }
    b_ck_end(qts, "SLVSEA7B 8.7.1: R/W fields store");
}

/*
 * B-PMIC-4.  Read-only registers ignore writes (8.7.1 type R): INT_TOP and
 * the group summaries, the STAT_ registers, GPIO_IN_1/2, RECOV_CNT_REG_1,
 * the ESM error counters, MANUFACTURING_VER.
 */
static void test_ro_registers(void)
{
    QTestState *qts = pm_start();
    static const uint8_t ro[] = {
        INT_TOP, INT_BUCK, 0x5f, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0x73,
        0x74, 0x75, 0x76, 0x77, GPIO_IN_1, GPIO_IN_2, RECOV_CNT_REG_1,
        ESM_MCU_ERR_CNT_REG, 0xa0, MANUFACTURING_VER,
    };

    for (size_t i = 0; i < ARRAY_SIZE(ro); i++) {
        int v0 = pm_rd(qts, ro[i]), a, b;

        pm_wr(qts, ro[i], 0xff);
        pm_wr(qts, INT_COMM_ERR, 0xff);  /* see B-PMIC-40 */
        a = pm_rd(qts, ro[i]);
        pm_wr(qts, ro[i], 0x00);
        pm_wr(qts, INT_COMM_ERR, 0xff);
        b = pm_rd(qts, ro[i]);
        if (a != v0 || b != v0) {
            b_note(" reg 0x%02x was 0x%02x, after 0xff 0x%02x, after 0x00 "
                   "0x%02x", ro[i], v0, a, b);
        }
    }
    b_ck_end(qts, "SLVSEA7B 8.7.1: type R registers ignore writes");
}

/*
 * B-PMIC-40.  Table 8-6 footnote 5: "I2C1, I2C2, or SPI address error only
 * occur in safety applications if the interface CRC feature is enabled";
 * the NVM has the CRC off (SLVUCI2A Table 4-11): a write to a read-only or
 * unused register address raises no COMM_ADR_ERR_INT.
 */
static void test_no_adr_err_without_crc(void)
{
    QTestState *qts = pm_start();

    pm_wr(qts, INT_COMM_ERR, 0xff);
    pm_wr(qts, INT_TOP, 0xff);
    CKH(pm_rd(qts, INT_COMM_ERR), 0x00);
    pm_wr(qts, STAT_BUCK1_2, 0xff);
    CKH(pm_rd(qts, INT_COMM_ERR), 0x00);
    pm_wr(qts, 0xf0, 0x55);              /* not in Table 8-23 */
    CKH(pm_rd(qts, INT_COMM_ERR), 0x00);
    CKH(pm_rd(qts, INT_FSM_ERR) & 0x10, 0x00);
    b_ck_end(qts, "SLVSEA7B Table 8-6 note 5: no COMM_ADR_ERR_INT while the "
             "interface CRC is disabled");
}

/*
 * B-PMIC-5.  8.5.2.4 Auto-Increment: "Every time an 8-bit word is sent to
 * the device, the internal address index counter is incremented by one and
 * the next register is written"; reads likewise (tps6594-i2c.c reads
 * several registers in one message).
 */
static void test_auto_increment(void)
{
    QTestState *qts = pm_start();
    const uint8_t w[3] = { 0x11, 0x22, 0x33 };
    uint8_t d[3] = { 0 };

    CKT(bi2c_write_n(qts, PM_BUS, PM_ADDR, SCRATCH_PAD_REG_2, w, 2));
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0x11);
    CKH(pm_rd(qts, SCRATCH_PAD_REG_3), 0x22);
    CKT(bi2c_write_n(qts, PM_BUS, PM_ADDR, ESM_MCU_DELAY1_REG, w, 2));
    CKT(bi2c_read_n(qts, PM_BUS, PM_ADDR, ESM_MCU_DELAY1_REG, d, 2));
    CKH(d[0], 0x11);
    CKH(d[1], 0x22);
    CKT(bi2c_read_n(qts, PM_BUS, PM_ADDR, DEV_REV, d, 3));
    CKH(d[0], 0x82);
    CKH(d[1], 0x3a);
    CKH(d[2], 0x05);
    b_ck_end(qts, "SLVSEA7B 8.5.2.4 auto-increment of the register address");
}

/*
 * B-PMIC-6.  8.6.1: "each of the above listed register pages has its own
 * 7-bit I2C device address": page 0 at I2C1_ID (0x48), page 1 at +1, page 2
 * at +2, page 3 at +3 on I2C1.  8.6.2: page 1 is "protected against read or
 * write access when the device is in normal functional mode", so it is not
 * an alias of page 0.
 */
static void test_pages(void)
{
    QTestState *qts = pm_start();

    CKT(bi2c_probe(qts, PM_BUS, 0x48));
    CKT(bi2c_probe(qts, PM_BUS, 0x49));
    CKT(bi2c_probe(qts, PM_BUS, 0x4a));
    CKT(bi2c_probe(qts, PM_BUS, 0x4b));
    /* not an alias: page 0's DEV_REV does not show at the page 1 address */
    CKT(bi2c_read(qts, PM_BUS, 0x49, DEV_REV) != 0x82);
    /* a write to a page 1 address does not land in page 0 */
    bi2c_write(qts, PM_BUS, 0x49, SCRATCH_PAD_REG_2, 0x5a);
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0x00);
    b_ck_end(qts, "SLVSEA7B 8.6.1: pages 0-3 answer at I2C1_ID+0..3");
}

/*
 * B-PMIC-7.  8.6.4.2 Register Write Protection: "User must write '0x9B' to
 * the REGISTER_LOCK register to unlock ... Writing any value other than
 * '0x9B' activates the lock again"; REGISTER_LOCK_STATUS 1 = locked; the
 * interrupt registers 0x5a-0x6c and the ESM/WDOG configuration registers
 * are not under this lock; "During start-up ... the user registers are
 * unlocked automatically"; 8.7.1: the written byte is not stored.
 */
static void test_register_lock(void)
{
    QTestState *qts = pm_start();

    CKH(pm_rd(qts, REGISTER_LOCK) & 1, 0);          /* unlocked at start */
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x11);
    pm_wr(qts, BUCK1_VOUT_2, 0x70);
    pm_wr(qts, REGISTER_LOCK, 0x00);                /* lock */
    CKH(pm_rd(qts, REGISTER_LOCK), 0x01);
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x22);
    pm_wr(qts, BUCK1_VOUT_2, 0x60);
    pm_wr(qts, MASK_BUCK1_2, 0x33);
    pm_wr(qts, GPIO_OUT_1, 0x10);
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0x11);
    CKH(pm_rd(qts, BUCK1_VOUT_2), 0x70);
    CKH(pm_rd(qts, MASK_BUCK1_2), 0x00);
    CKH(pm_rd(qts, GPIO_OUT_1), 0x00);
    /* ESM configuration has its own lock (8.6.4.1): still writable */
    pm_wr(qts, ESM_MCU_DELAY1_REG, 0x12);
    CKH(pm_rd(qts, ESM_MCU_DELAY1_REG), 0x12);
    /* interrupt registers can still be cleared while locked */
    pm_gpio(qts, 10, 1);
    pm_gpio(qts, 10, 0);                 /* falling edge: unmasked by NVM */
    CKH(pm_rd(qts, INT_GPIO) & 0x02, 0x02);
    pm_wr(qts, INT_GPIO, 0x02);
    CKH(pm_rd(qts, INT_GPIO) & 0x02, 0x00);
    /* another wrong key keeps it locked; the key itself is not stored */
    pm_wr(qts, REGISTER_LOCK, 0x9a);
    CKH(pm_rd(qts, REGISTER_LOCK), 0x01);
    pm_wr(qts, REGISTER_LOCK, 0x9b);
    CKH(pm_rd(qts, REGISTER_LOCK), 0x00);
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x22);
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0x22);
    b_ck_end(qts, "SLVSEA7B 8.6.4.2 REGISTER_LOCK (0x9B unlocks)");
}

/* ------------------------------------------------------------------ */
/* Interrupts                                                          */

/*
 * B-PMIC-8.  SLVUCI2A 6.1: "Upon a successful power up, the BIST_PASS_INT
 * and ENABLE_INT interrupts are set"; 6.2: "The nINT pin goes [active] to
 * indicate to the MCU that interrupts have occurred"; INT_TOP shows
 * STARTUP_INT and MISC_INT (8.3.9); STAT_STARTUP.ENABLE_STAT and
 * GPIO_IN_2.NPWRON_IN show the ENABLE pin high.
 */
static void test_startup_ints(void)
{
    QTestState *qts = pm_start();

    CKH(pm_rd(qts, INT_STARTUP) & ST_ENABLE_INT, ST_ENABLE_INT);
    CKH(pm_rd(qts, INT_MISC) & MISC_BIST_PASS, MISC_BIST_PASS);
    CKH(pm_rd(qts, INT_TOP), TOP_STARTUP | TOP_MISC);
    CKH(pm_rd(qts, STAT_STARTUP) & 0x02, 0x02);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x08, 0x08);
    /* cleared as SLVUCI2A 6.1 does */
    pm_wr(qts, INT_MISC, 0x01);
    pm_wr(qts, INT_STARTUP, 0x26);
    CKH(pm_rd(qts, INT_TOP), 0x00);
    b_ck_end(qts, "SLVUCI2A 6.1: ENABLE_INT and BIST_PASS_INT set after "
             "power-up");
}

/*
 * B-PMIC-9.  8.3.9: the hierarchy INT_TOP -> INT_GPIO -> INT_GPIO1_8; "write
 * '1' to the corresponding interrupt register bit to clear"; the summary
 * bits are read-only and clear when their sources are cleared; all
 * interrupts combine on nINT.
 */
static void test_int_hierarchy_w1c(void)
{
    QTestState *qts = pm_start();

    nint_prime(qts);
    CKH(pm_rd(qts, INT_TOP), 0x00);
    CKT(!nint_active(qts));
    /* GPIO10 rising (unmasked by nint_prime) */
    pm_gpio(qts, 10, 1);
    CKH(pm_rd(qts, INT_GPIO), 0x02);
    CKH(pm_rd(qts, INT_TOP), TOP_GPIO);
    CKT(nint_active(qts));
    /* GPIO8 falling: unmask, pull the pin low (it idles high? drive it) */
    pm_gpio(qts, 8, 1);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0x7f);
    pm_gpio(qts, 8, 0);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x80);
    CKH(pm_rd(qts, INT_GPIO), 0x0a);             /* GPIO1_8_INT summary */
    /* writing 0 clears nothing; writing 1 to a summary bit neither */
    pm_wr(qts, INT_GPIO1_8, 0x00);
    pm_wr(qts, INT_GPIO, 0x08);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x80);
    CKH(pm_rd(qts, INT_GPIO), 0x0a);
    CKH(pm_rd(qts, INT_TOP), TOP_GPIO);
    /* clear one source: the other keeps the summaries and nINT */
    pm_wr(qts, INT_GPIO1_8, 0x80);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x00);
    CKH(pm_rd(qts, INT_GPIO), 0x02);
    CKH(pm_rd(qts, INT_TOP), TOP_GPIO);
    CKT(nint_active(qts));
    pm_wr(qts, INT_GPIO, 0x02);
    CKH(pm_rd(qts, INT_GPIO), 0x00);
    CKH(pm_rd(qts, INT_TOP), 0x00);
    CKT(!nint_active(qts));
    b_ck_end(qts, "SLVSEA7B 8.3.9 interrupt hierarchy, W1C, nINT");
}

/*
 * B-PMIC-10.  8.3.9: "When an interrupt is masked, the interrupt bit is not
 * updated when the associated event occurs, the nINT line is not affected,
 * and the event is not recorded.  If an interrupt is masked after the event
 * occurred, the interrupt register bit reflects the event until the bit is
 * cleared."
 */
static void test_int_mask(void)
{
    QTestState *qts = pm_start();

    nint_prime(qts);
    /* GPIO8: both edges masked by NVM */
    pm_gpio(qts, 8, 1);
    pm_gpio(qts, 8, 0);
    pm_gpio(qts, 8, 1);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x00);
    CKH(pm_rd(qts, INT_TOP), 0x00);
    CKT(!nint_active(qts));
    /* unmask rising only: the falling edge is not recorded */
    pm_wrm(qts, MASK_GPIO1_8_RISE, 0x00, 0x7f);
    pm_gpio(qts, 8, 0);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x00);
    pm_gpio(qts, 8, 1);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x80);
    CKT(nint_active(qts));
    /* masked after the event: the bit stays until cleared */
    pm_wrm(qts, MASK_GPIO1_8_RISE, 0x80, 0x7f);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x80);
    pm_wr(qts, INT_GPIO1_8, 0x80);
    CKH(pm_rd(qts, INT_GPIO1_8), 0x00);
    CKT(!nint_active(qts));
    b_ck_end(qts, "SLVSEA7B 8.3.9 interrupt masks");
}

/* ------------------------------------------------------------------ */
/* GPIOs                                                               */

/*
 * B-PMIC-11.  8.7.1 GPIO_IN_1/GPIO_IN_2: "Level of GPIOn signal",
 * NPWRON_IN "Level of NPWRON/ENABLE signal"; read-only live levels.
 */
static void test_gpio_in(void)
{
    QTestState *qts = pm_start();

    pm_gpio(qts, 8, 0);
    pm_gpio(qts, 10, 0);
    CKH(pm_rd(qts, GPIO_IN_1) & 0x80, 0x00);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x02, 0x00);
    pm_gpio(qts, 8, 1);
    CKH(pm_rd(qts, GPIO_IN_1) & 0x80, 0x80);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x02, 0x00);
    pm_gpio(qts, 10, 1);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x02, 0x02);
    pm_gpio(qts, 8, 0);
    CKH(pm_rd(qts, GPIO_IN_1) & 0x80, 0x00);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x02, 0x02);
    /* masked edges set no interrupt (NVM masks: all but GPIO10 falling) */
    CKH(pm_rd(qts, INT_GPIO1_8), 0x00);
    b_ck_end(qts, "SLVSEA7B 8.7.1 GPIO_IN_1/2 live pin levels");
}

/*
 * B-PMIC-12.  8.3.7: a GPIO configured as general-purpose output
 * (GPIOn_SEL 0, GPIOn_DIR 1) drives its GPIOn_OUT bit.  NVM: GPIO5
 * push-pull output, low (SLVUCI2A Table 4-6); GPIO10 an input until its
 * DIR bit is set.
 */
static void test_gpio_out(void)
{
    QTestState *qts = pm_start();

    qtest_irq_intercept_out_named(qts, PMIC, "gpio-out");
    pm_wr(qts, GPIO_OUT_1, 0x10);                   /* GPIO5 high */
    CKH(qtest_get_irq(qts, 4), 1);
    CKH(pm_rd(qts, GPIO_OUT_1), 0x10);
    CKH(pm_rd(qts, GPIO_IN_1) & 0x10, 0x10);
    pm_wr(qts, GPIO_OUT_1, 0x00);
    CKH(qtest_get_irq(qts, 4), 0);
    CKH(pm_rd(qts, GPIO_IN_1) & 0x10, 0x00);
    /* GPIO10: OUT bit has no effect while an input */
    pm_wr(qts, GPIO_OUT_2, 0x02);
    CKH(qtest_get_irq(qts, 9), 0);
    pm_wr(qts, GPIO_CONF(10), 0x01);                /* push-pull output */
    CKH(qtest_get_irq(qts, 9), 1);
    pm_wr(qts, GPIO_OUT_2, 0x00);
    CKH(qtest_get_irq(qts, 9), 0);
    b_ck_end(qts, "SLVSEA7B 8.3.7 GPIO outputs follow GPIOn_OUT when DIR=1");
}

/* ------------------------------------------------------------------ */
/* Mission states (PFSM of the TPS6594133A-Q1, SLVUCI2A chapter 5/6)    */

static int nrst(QTestState *qts)
{
    return pm_rd(qts, ENABLE_DRV_STAT) &
           (STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
}

/*
 * B-PMIC-13.  ACTIVE after power-up (STARTUP_DEST = ACTIVE): nRSTOUT and
 * nRSTOUT_SoC released (8.3.8: the PFSM sets the NRSTOUT and NRSTOUT_SOC
 * bits at the end of the power-up sequence; ENABLE_DRV_STAT shows the pin
 * levels), EN_DRV low until the MCU sets ENABLE_DRV.
 */
static void test_active_after_power_up(void)
{
    QTestState *qts = pm_start();

    CKH(pm_rd(qts, MISC_CTRL) & 0x03, 0x03);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & 0x07,
        STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    /* the rails of both groups are on: BUCK1 (MCU), BUCK3 (SOC) */
    CKH(pm_rd(qts, BUCK1_CTRL) & 1, 1);
    CKH(pm_rd(qts, BUCK3_CTRL) & 1, 1);
    b_ck_end(qts, "SLVUCI2A 5.1/5.3.8: ACTIVE after power-up, resets "
             "released");
}

/*
 * B-PMIC-14.  SLVUCI2A Table 6-2 / 6.2.2 and SLVSEA7B Table 8-20: with the
 * start-up interrupts cleared, NSLEEP1 1->0 with NSLEEP2 = 1 goes to MCU
 * ONLY (TO_MCU: the SoC rail group off, nRSTOUT_SoC low, the MCU stays
 * up); NSLEEP1 0->1 returns to ACTIVE.
 */
static void test_nsleep_mcu_only(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x80, 0x7f);       /* I2C_7: 6.2.2 */
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);    /* NSLEEP2 only */
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, MISC_CTRL) & 0x03, 0x01);
    CKH(pm_rd(qts, BUCK1_CTRL) & 1, 1);              /* MCU group on */
    CKH(pm_rd(qts, BUCK3_CTRL) & 1, 0);              /* SOC group off */
    CKH(pm_rd(qts, LDO3_CTRL) & 1, 0);
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, BUCK3_CTRL) & 1, 1);
    b_ck_end(qts, "SLVUCI2A 6.2.2: NSLEEP1=0/NSLEEP2=1 is MCU ONLY, back to "
             "ACTIVE with both 1");
}

/*
 * B-PMIC-15.  CONFIG_1 NSLEEPn_MASK: "1h = NSLEEPn(B) does not affect FSM
 * state transitions" (Table 8-20: with NSLEEP1 masked its level is "don't
 * care").
 */
static void test_nsleep_masked(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_wrm(qts, CONFIG_1, 0xc0, 0x3f);
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x00, 0xfc);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, BUCK3_CTRL) & 1, 1);
    b_ck_end(qts, "SLVSEA7B CONFIG_1 NSLEEPn_MASK: masked NSLEEP bits do not "
             "move the FSM");
}

/*
 * B-PMIC-16.  SLVUCI2A 6.2: "The ENABLE_INT prohibits the PMICs from
 * processing any lower priority triggers below the 'ON Request' ... the
 * PMICs are in the ACTIVE state even though the NSLEEP1 and NSLEEP2 bits
 * are both cleared.  Once the ENABLE_INT is cleared the state is defined by
 * Table 6-2."  The ENABLE pin is level sensitive (Table 8-17/8-19): low is
 * the OFF request to STANDBY, high the ON request with ENABLE_INT.
 */
static void test_enable_pin(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_pin(qts, "enable", 0, 0);
    qtest_clock_step(qts, 1000 * MS);
    /* STANDBY: resets asserted, rails off, I2C1 still answers */
    CKH(nrst(qts), 0);
    CKH(pm_rd(qts, BUCK1_CTRL) & 1, 0);
    CKH(pm_rd(qts, STAT_STARTUP) & 0x02, 0x00);
    CKH(pm_rd(qts, GPIO_IN_2) & 0x08, 0x00);
    CKH(pm_rd(qts, DEV_REV), 0x82);
    pm_pin(qts, "enable", 0, 1);
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);          /* the SoC was reset on the way */
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, INT_STARTUP) & ST_ENABLE_INT, ST_ENABLE_INT);
    CKH(pm_rd(qts, STAT_STARTUP) & 0x02, 0x02);
    /* NSLEEP bits: 6.2 expects them 0 here; ACTIVE while ENABLE_INT pends */
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    pm_wr(qts, INT_STARTUP, ST_ENABLE_INT);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), STAT_NRSTOUT_IN);                 /* now MCU ONLY */
    b_ck_end(qts, "SLVUCI2A 6.2/6.3: ENABLE low = STANDBY, high = ACTIVE with "
             "ENABLE_INT gating NSLEEP");
}

/*
 * B-PMIC-17.  ENABLE_MASK: Table 8-6 "ENABLE pin rise ... ENABLE_INT = 1,
 * mask ENABLE_MASK": with the mask set a rising ENABLE pin records no
 * ENABLE_INT.  (Whether the masked pin still forces STANDBY is not tested:
 * 8.4.1.2.4.1 says the device "does no longer react to the changing state
 * of the pin", Table 8-6 gives the low state no mask.)
 */
static void test_enable_mask(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_wrm(qts, MASK_STARTUP, 0x02, 0xfd);
    pm_pin(qts, "enable", 0, 0);
    qtest_clock_step(qts, 1000 * MS);
    pm_pin(qts, "enable", 0, 1);
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(pm_rd(qts, INT_STARTUP) & ST_ENABLE_INT, 0);
    b_ck_end(qts, "SLVSEA7B Table 8-6: ENABLE_MASK=1 records no ENABLE_INT");
}

/*
 * B-PMIC-18.  8.7.1 FSM_I2C_TRIGGERS: bits 3:0 "automatically cleared.
 * Writing this bit 1 creates PFSM trigger pulse", bits 7:4 plain R/W.
 * SLVUCI2A Table 5-1: I2C_1 runs the runtime BIST with no state change
 * (BIST_PASS_INT when done), I2C_3 is the lowest-priority trigger.
 */
static void test_i2c_triggers(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_wr(qts, FSM_I2C_TRIGGERS, 0xf0);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS), 0xf0);
    pm_wr(qts, FSM_I2C_TRIGGERS, 0x50);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS), 0x50);
    pm_wr(qts, FSM_I2C_TRIGGERS, 0x08);              /* I2C_3 pulse */
    qtest_clock_step(qts, 10 * MS);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS), 0x00);
    pm_wr(qts, FSM_I2C_TRIGGERS, 0x02);              /* I2C_1: runtime BIST */
    qtest_clock_step(qts, 1000 * MS);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS), 0x00);
    CKH(pm_rd(qts, INT_MISC) & MISC_BIST_PASS, MISC_BIST_PASS);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    b_ck_end(qts, "SLVSEA7B FSM_I2C_TRIGGERS self-clearing bits 3:0; SLVUCI2A "
             "Table 5-1 I2C_1 = runtime BIST");
}

/*
 * B-PMIC-19.  SLVUCI2A 6.3 Entering and Exiting Standby, the listed
 * sequence: LP_STANDBY_SEL=0, mask NSLEEP, GPIO4 = WKUP1, unmask its
 * falling edge, I2C_0 = TO_STANDBY; "After the GPIO4 has gone low and the
 * PMICs have returned to the ACTIVE state".  In STANDBY "all device
 * resources are powered down" (5.1) and I2C1 stays reachable (LDOVINT on).
 */
static void test_standby_wkup(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_gpio(qts, 4, 1);                              /* 6.2.3 note: high */
    pm_wrm(qts, RTC_CTRL_2, 0x00, 0xf7);
    pm_wrm(qts, CONFIG_1, 0xc0, 0x3f);
    pm_wrm(qts, GPIO_CONF(4), 0xc0, 0x3f);
    pm_wrm(qts, INT_GPIO1_8, 0x08, 0x00);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xf7);
    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x01, 0xfe);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts), 0);
    CKH(pm_rd(qts, BUCK1_CTRL) & 1, 0);
    CKH(pm_rd(qts, BUCK3_CTRL) & 1, 0);
    CKH(pm_rd(qts, FSM_I2C_TRIGGERS) & 1, 0);        /* self-cleared */
    pm_gpio(qts, 4, 0);                              /* wake */
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, BUCK1_CTRL) & 1, 1);
    CKH(pm_rd(qts, INT_GPIO1_8) & 0x08, 0x08);
    CKH(pm_rd(qts, INT_TOP) & TOP_GPIO, TOP_GPIO);
    b_ck_end(qts, "SLVUCI2A 6.3: I2C_0 to STANDBY, GPIO4 (WKUP1) falling edge "
             "back to ACTIVE");
}

/*
 * B-PMIC-20.  SLVUCI2A 6.4 Entering and Exiting LP_STANDBY, the listed
 * sequence with LP_STANDBY_SEL=1; SLVSEA7B 8.4.1.7: in LP_STANDBY LDOVINT
 * is off, "all LDOVINT registers ... are reset" and reloaded from NVM at
 * the wake-up, while the RTC-domain registers (SCRATCH_PAD, GPIO3/4
 * control, RTC) keep their values; 6.4: "when the PMICs return from
 * LP_STANDBY the PFSM triggers are gated by the ENABLE_INT".
 */
static void test_lp_standby_wkup(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_gpio(qts, 4, 1);
    pm_wr(qts, SCRATCH_PAD_REG_2, 0xa5);             /* RTC domain */
    pm_wr(qts, BUCK1_VOUT_2, 0x55);                  /* LDOVINT domain */
    pm_wr(qts, MASK_BUCK1_2, 0x33);
    pm_wrm(qts, RTC_CTRL_2, 0x08, 0xf7);
    pm_wrm(qts, CONFIG_1, 0xc0, 0x3f);
    pm_wrm(qts, GPIO_CONF(4), 0xc0, 0x3f);
    pm_wrm(qts, RTC_CTRL_2, 0x60, 0x9f);
    pm_wrm(qts, INT_GPIO1_8, 0x08, 0x00);
    pm_wrm(qts, MASK_GPIO1_8_FALL, 0x00, 0xf7);
    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x01, 0xfe);
    qtest_clock_step(qts, 1000 * MS);
    /* LDOVINT off: the digital core does not answer on I2C */
    CKT(!bi2c_probe(qts, PM_BUS, PM_ADDR));
    pm_gpio(qts, 4, 0);
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKT(bi2c_probe(qts, PM_BUS, PM_ADDR));
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0xa5);
    CKH(pm_rd(qts, BUCK1_VOUT_2), 0x73);
    CKH(pm_rd(qts, MASK_BUCK1_2), 0x00);
    CKH(pm_rd(qts, CONFIG_1) & 0xc0, 0x00);          /* NVM again */
    CKH(pm_rd(qts, GPIO_CONF(4)) & 0xe0, 0xc0);      /* RTC domain kept */
    CKH(pm_rd(qts, INT_GPIO1_8) & 0x08, 0x08);
    CKH(pm_rd(qts, INT_STARTUP) & ST_ENABLE_INT, ST_ENABLE_INT);
    b_ck_end(qts, "SLVUCI2A 6.4 / SLVSEA7B 8.4.1.7: LP_STANDBY and wake by "
             "LP_WKUP1, LDOVINT registers reloaded, RTC domain kept");
}

/*
 * B-PMIC-21.  8.7.1 SOFT_REBOOT_REG: a 1 written asks for a soft reboot
 * and the bit clears itself; INT_STARTUP.SOFT_REBOOT_INT flags that a soft
 * reboot took place (unmasked in this NVM).
 * HW-VERIFY(board): the device is back in ACTIVE with resets released
 * 500 ms after the request; TI: SLVSEA7B gives no timing for the soft
 * reboot; check: write 0xAB = 1 on the EVM and watch nRSTOUT.
 */
static void test_soft_reboot(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x77);
    pm_wr(qts, SOFT_REBOOT_REG, 0x01);
    qtest_clock_step(qts, 1000 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(pm_rd(qts, SOFT_REBOOT_REG) & 1, 0);
    CKH(pm_rd(qts, INT_STARTUP) & ST_SOFT_REBOOT_INT, ST_SOFT_REBOOT_INT);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    b_ck_end(qts, "SLVSEA7B SOFT_REBOOT self-clears and sets SOFT_REBOOT_INT");
}

/*
 * B-PMIC-22.  8.7.1 RECOV_CNT_REG_2: RECOV_CNT_THR R/W, RECOV_CNT_CLR
 * "Write 1 to clear the counter.  This bit is automatically set back to
 * 0"; RECOV_CNT_REG_1 read-only, 0 after a clean power-up.
 */
static void test_recov_cnt(void)
{
    QTestState *qts = pm_start();

    CKH(pm_rd(qts, RECOV_CNT_REG_1), 0x00);
    pm_wr(qts, RECOV_CNT_REG_2, 0x05);
    CKH(pm_rd(qts, RECOV_CNT_REG_2), 0x05);
    pm_wr(qts, RECOV_CNT_REG_2, 0x15);
    CKH(pm_rd(qts, RECOV_CNT_REG_2), 0x05);
    CKH(pm_rd(qts, RECOV_CNT_REG_1), 0x00);
    b_ck_end(qts, "SLVSEA7B RECOV_CNT_REG_1/2");
}

/* ------------------------------------------------------------------ */
/* ESM (8.3.12)                                                         */

/* U-Boot esm_pmic.c: clear INT_ESM, MODE_CFG = EN|ENDRV, unmask, START. */
static void esm_mcu_setup(QTestState *qts, uint8_t mode, uint8_t d1,
                          uint8_t d2)
{
    pm_pin(qts, "nerr-mcu", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_MCU_DELAY1_REG, d1);
    pm_wr(qts, ESM_MCU_DELAY2_REG, d2);
    pm_wr(qts, ESM_MCU_MODE_CFG, mode);
    pm_wr(qts, MASK_ESM, 0x07);          /* ESM_SoC masked, ESM_MCU open */
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
}

/*
 * B-PMIC-23.  8.3.12.1 steps 1-8 in Level Mode with ESM_MCU_ENDRV=1:
 * pin low -> ESM_MCU_PIN_INT (and ESM_INT, FSM_ERR_INT, nINT); delay-1
 * (DELAY1 x 2.048 ms) elapses -> ENABLE_DRV cleared, delay-2 starts with
 * ESM_MCU_FAIL_INT; delay-2 elapses -> ESM_MCU_START cleared,
 * ESM_MCU_RST_INT set (the ESM_MCU_RST trigger: warm reset in ACTIVE,
 * SLVUCI2A Table 5-1 trigger 7).
 * HW-VERIFY(board): ESM_MCU_FAIL_INT still reads 1 next to ESM_MCU_RST_INT
 * after the warm reset; TI: 8.3.12.1 step 8 "sets interrupt bits
 * ESM_MCU_FAIL_INT and ESM_MCU_RST_INT", 8.4.1.7 lists only the RST bit in
 * the RTC domain; check: on the EVM hold MCU_SAFETY_ERRORn low with the
 * ESM started, read 0x6C after the reset.
 */
static void test_esm_level_full(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    nint_prime(qts);
    esm_mcu_setup(qts, 0x60, 10, 10);    /* 20.48 ms each */
    CKH(pm_rd(qts, INT_ESM), 0x00);
    CKT(!nint_active(qts));
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 1 * MS);       /* deglitch */
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_ESM_INT, FSM_ESM_INT);
    CKH(pm_rd(qts, INT_TOP) & TOP_FSM_ERR, TOP_FSM_ERR);
    CKT(nint_active(qts));
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 1);
    qtest_clock_step(qts, 15 * MS);      /* inside delay-1 */
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    qtest_clock_step(qts, 10 * MS);      /* 26 ms: delay-1 over */
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN | ESM_MCU_FAIL);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 1);
    qtest_clock_step(qts, 25 * MS);      /* 51 ms: delay-2 over */
    bi2c_init(qts, BI2C_WKUP0);
    CKH(pm_rd(qts, INT_ESM) & (ESM_MCU_RST | ESM_MCU_FAIL),
        ESM_MCU_RST | ESM_MCU_FAIL);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 0);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 ESM_MCU level mode error handling");
}

/*
 * B-PMIC-24.  8.3.12.1 step 3: "If the ESM-error is no longer present and
 * MCU has cleared the related interrupt bit ESM_MCU_PIN_INT ... before the
 * delay-1 timer elapses, the device releases the nINT pin, the ESM resets
 * the delay-1 and delay-2 timers and continues to monitor its input pin."
 * Step 4: an uncleared PIN_INT alone lets delay-1 run on.
 */
static void test_esm_level_recover(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    nint_prime(qts);
    esm_mcu_setup(qts, 0x60, 10, 10);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 5 * MS);
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 1 * MS);
    pm_wr(qts, INT_ESM, ESM_MCU_PIN);
    CKH(pm_rd(qts, INT_ESM), 0x00);
    CKT(!nint_active(qts));
    qtest_clock_step(qts, 60 * MS);      /* past delay-1 + delay-2 */
    CKH(pm_rd(qts, INT_ESM), 0x00);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 1);
    /* a new error starts a fresh delay-1 */
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 15 * MS);
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    /* pin back high but the interrupt left pending: delay-1 runs on */
    pm_pin(qts, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 10 * MS);
    CKH(pm_rd(qts, INT_ESM) & (ESM_MCU_PIN | ESM_MCU_FAIL),
        ESM_MCU_PIN | ESM_MCU_FAIL);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 steps 3/4: recovery needs pin high and "
             "PIN_INT cleared before delay-1 ends");
}

/*
 * B-PMIC-25.  8.3.12.1 step 5: "If the delay-2 timer ... is set to 0, then
 * the ESM skips steps 6" (no FAIL_INT phase): at the end of delay-1 the
 * device goes straight to step 8 (START cleared, FAIL_INT and RST_INT).
 * ESM_MCU_ENDRV=0: ENABLE_DRV is not cleared at delay-1.
 */
static void test_esm_level_no_delay2(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    esm_mcu_setup(qts, 0x40, 10, 0);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 15 * MS);
    CKH(pm_rd(qts, INT_ESM), ESM_MCU_PIN);
    qtest_clock_step(qts, 10 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(pm_rd(qts, INT_ESM) & ESM_MCU_RST, ESM_MCU_RST);
    CKH(pm_rd(qts, ESM_MCU_START_REG) & 1, 0);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 step 5: DELAY2 = 0 skips the FAIL phase");
}

/*
 * B-PMIC-26.  8.3.12: "When the corresponding ESM is started, the
 * following configuration registers are write protected and can only be
 * read": ESM_MCU_DELAY1/2, MODE_CFG, HMAX/HMIN/LMAX/LMIN; the ESM_SoC set
 * is protected by ESM_SOC_START only.
 */
static void test_esm_config_lock(void)
{
    QTestState *qts = pm_start();
    static const uint8_t cfg[] = { 0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96 };

    pm_stay_active(qts);
    esm_mcu_setup(qts, 0x60, 0x21, 0x22);
    for (size_t i = 0; i < ARRAY_SIZE(cfg); i++) {
        int v0 = pm_rd(qts, cfg[i]);

        pm_wr(qts, cfg[i], v0 ^ 0x0f);
        if (pm_rd(qts, cfg[i]) != v0) {
            b_note(" ESM_MCU config 0x%02x written while started: 0x%02x -> "
                   "0x%02x", cfg[i], v0, pm_rd(qts, cfg[i]));
        }
    }
    /* the ESM_SoC registers are not started: writable */
    pm_wr(qts, 0x99, 0x44);
    CKH(pm_rd(qts, 0x99), 0x44);
    /* stop: writable again */
    pm_wr(qts, ESM_MCU_START_REG, 0x00);
    pm_wr(qts, ESM_MCU_DELAY1_REG, 0x55);
    CKH(pm_rd(qts, ESM_MCU_DELAY1_REG), 0x55);
    b_ck_end(qts, "SLVSEA7B 8.3.12: ESM configuration write-protected while "
             "started");
}

/*
 * B-PMIC-27.  8.3.12: "If the MCU clears a start bit, the ESM stops
 * monitoring its input pin"; NVM ESM_MCU_EN = 0: a low pin does nothing
 * while not started or not enabled; step 1: with ESM_MCU_PIN_MASK = 1 the
 * PIN interrupt bit is not set.
 */
static void test_esm_not_started_and_mask(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 60 * MS);
    CKH(pm_rd(qts, INT_ESM), 0x00);                  /* not enabled */
    pm_pin(qts, "nerr-mcu", 0, 1);
    esm_mcu_setup(qts, 0x60, 10, 10);
    pm_wr(qts, ESM_MCU_START_REG, 0x00);             /* stopped again */
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 60 * MS);
    CKH(pm_rd(qts, INT_ESM), 0x00);
    pm_pin(qts, "nerr-mcu", 0, 1);
    /* started with the PIN interrupt masked */
    pm_wr(qts, MASK_ESM, 0x0f);
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
    pm_pin(qts, "nerr-mcu", 0, 0);
    qtest_clock_step(qts, 5 * MS);
    CKH(pm_rd(qts, INT_ESM) & ESM_MCU_PIN, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.12: no monitoring unless enabled and started; "
             "PIN mask");
}

/*
 * B-PMIC-28.  8.3.12.1.2 PWM mode: a bad event adds 2 to
 * ESM_MCU_ERR_CNT[4:0], a good event subtracts 1; 8.3.12.1.2.3 case 2: pin
 * high at start, no falling edge within tHIGH_MAX_TH = 15 us x (HMAX + 1):
 * bad event, and "each time the signal further exceeds the maximum
 * threshold, the ESM detects a bad event"; the error handling starts when
 * the counter exceeds ESM_MCU_ERR_CNT_TH; "The device clears each ESM
 * error counter when ESM_x_START=0".
 */
static void test_esm_pwm_counter(void)
{
    QTestState *qts = pm_start();
    int c1, c2;

    pm_stay_active(qts);
    pm_pin(qts, "nerr-mcu", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, ESM_MCU_DELAY1_REG, 0xff);
    pm_wr(qts, ESM_MCU_DELAY2_REG, 0xff);
    pm_wr(qts, ESM_MCU_HMAX_REG, 199);   /* 3.0 ms */
    pm_wr(qts, ESM_MCU_HMIN_REG, 65);    /* 0.99 ms */
    pm_wr(qts, ESM_MCU_LMAX_REG, 199);
    pm_wr(qts, ESM_MCU_LMIN_REG, 65);
    pm_wr(qts, ESM_MCU_MODE_CFG, 0xc0 | 5);          /* PWM, EN, TH = 5 */
    pm_wr(qts, MASK_ESM, 0x07);
    pm_wr(qts, ESM_MCU_START_REG, 0x01);
    CKH(pm_rd(qts, ESM_MCU_ERR_CNT_REG), 0);
    qtest_clock_step(qts, 3500000);      /* one HMAX exceeded */
    c1 = pm_rd(qts, ESM_MCU_ERR_CNT_REG);
    CKH(c1, 2);
    CKH(pm_rd(qts, INT_ESM), 0x00);      /* 2 <= threshold 5 */
    qtest_clock_step(qts, 3 * MS);       /* a second one */
    c2 = pm_rd(qts, ESM_MCU_ERR_CNT_REG);
    CKH(c2, 4);
    /* good periods (2 ms low, 2 ms high) count down by one each */
    for (int k = 0; k < 3; k++) {
        pm_pin(qts, "nerr-mcu", 0, 0);
        qtest_clock_step(qts, 2 * MS);
        pm_pin(qts, "nerr-mcu", 0, 1);
        qtest_clock_step(qts, 2 * MS);
    }
    CKT(pm_rd(qts, ESM_MCU_ERR_CNT_REG) < c2);
    /* stuck high again: past the threshold the PIN interrupt is raised */
    qtest_clock_step(qts, 14 * MS);
    CKT(pm_rd(qts, ESM_MCU_ERR_CNT_REG) > 5);
    CKH(pm_rd(qts, INT_ESM) & ESM_MCU_PIN, ESM_MCU_PIN);
    pm_wr(qts, ESM_MCU_START_REG, 0x00);
    CKH(pm_rd(qts, ESM_MCU_ERR_CNT_REG), 0);
    b_ck_end(qts, "SLVSEA7B 8.3.12.1.2 ESM PWM mode error counter (+2/-1, "
             "threshold, cleared at START=0)");
}

/*
 * B-PMIC-29.  ESM_SoC (8.3.12.1 step 8b): pin nERR_SoC low through both
 * delays -> ESM_SOC_START cleared, ESM_SOC_FAIL_INT and ESM_SOC_RST_INT;
 * SLVUCI2A Table 5-1 trigger 8 "ESM SOC Error": ACTIVE stays ACTIVE
 * (ESM_SOC_ERROR sequence), the MCU is not reset.
 */
static void test_esm_soc_level(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    pm_pin(qts, "nerr-soc", 0, 1);
    pm_wr(qts, INT_ESM, 0x3f);
    pm_wr(qts, 0x99, 5);
    pm_wr(qts, 0x9a, 5);
    pm_wr(qts, 0x9b, 0x40);
    pm_wr(qts, MASK_ESM, 0x38);
    pm_wr(qts, ESM_SOC_START_REG, 0x01);
    pm_pin(qts, "nerr-soc", 0, 0);
    qtest_clock_step(qts, 2 * MS);
    CKH(pm_rd(qts, INT_ESM), ESM_SOC_PIN);
    qtest_clock_step(qts, 11 * MS);      /* delay-1 10.24 ms over */
    CKH(pm_rd(qts, INT_ESM), ESM_SOC_PIN | ESM_SOC_FAIL);
    qtest_clock_step(qts, 11 * MS);
    CKH(pm_rd(qts, INT_ESM) & (ESM_SOC_RST | ESM_SOC_FAIL),
        ESM_SOC_RST | ESM_SOC_FAIL);
    CKH(pm_rd(qts, ESM_SOC_START_REG) & 1, 0);
    qtest_clock_step(qts, 1000 * MS);
    CKH(nrst(qts) & STAT_NRSTOUT_IN, STAT_NRSTOUT_IN);  /* MCU not reset */
    b_ck_end(qts, "SLVSEA7B 8.3.12.1 ESM_SoC level mode");
}

/* ------------------------------------------------------------------ */
/* RTC (8.3.10)                                                         */

static void rtc_set(QTestState *qts, uint8_t ss, uint8_t mm, uint8_t hh,
                    uint8_t dd, uint8_t mo, uint8_t yy)
{
    const uint8_t t[6] = { ss, mm, hh, dd, mo, yy };

    pm_wrm(qts, RTC_CTRL_1, 0x00, 0xfe);             /* stop */
    for (int i = 0; i < 6; i++) {
        pm_wr(qts, RTC_SECONDS + i, t[i]);
    }
}

/* rtc-tps6594.c probe / SLVUCI2A 6.2.3: enable the crystal, then start. */
static void rtc_run(QTestState *qts)
{
    pm_wrm(qts, RTC_CTRL_2, 0x01, 0xfe);
    pm_wrm(qts, RTC_CTRL_1, 0x01, 0xfe);
}

static uint32_t rtc_hms(QTestState *qts)
{
    return (pm_rd(qts, RTC_HOURS) << 16) | (pm_rd(qts, RTC_MINUTES) << 8) |
           pm_rd(qts, RTC_SECONDS);
}

static uint32_t rtc_ymd(QTestState *qts)
{
    return (pm_rd(qts, RTC_YEARS) << 16) | (pm_rd(qts, RTC_MONTHS) << 8) |
           pm_rd(qts, RTC_DAYS);
}

#define SEC 1000000000ll

/*
 * B-PMIC-30.  RTC after power-up: RTC_STATUS reset 0x80 (POWER_UP = 1,
 * RUN = 0), RTC_CTRL_1.STOP_RTC = 0 "RTC is frozen": time does not move;
 * POWER_UP is cleared by writing 1; RTC_RESET_STATUS "can only be set to
 * one".
 */
static void test_rtc_reset_state(void)
{
    QTestState *qts = pm_start();
    uint32_t t0;

    CKH(pm_rd(qts, RTC_STATUS), 0x80);
    CKH(pm_rd(qts, RTC_CTRL_1), 0x00);
    CKH(pm_rd(qts, RTC_INTERRUPTS), 0x00);
    t0 = rtc_hms(qts);
    qtest_clock_step(qts, 3 * SEC);
    CKH(rtc_hms(qts), t0);
    pm_wr(qts, RTC_STATUS, 0x00);
    CKH(pm_rd(qts, RTC_STATUS) & 0x80, 0x80);
    pm_wr(qts, RTC_STATUS, 0x80);
    CKH(pm_rd(qts, RTC_STATUS) & 0x80, 0x00);
    CKH(pm_rd(qts, RTC_RESET_STATUS) & 1, 0);
    pm_wr(qts, RTC_RESET_STATUS, 0x01);
    CKH(pm_rd(qts, RTC_RESET_STATUS) & 1, 1);
    pm_wr(qts, RTC_RESET_STATUS, 0x00);
    CKH(pm_rd(qts, RTC_RESET_STATUS) & 1, 1);
    b_ck_end(qts, "SLVSEA7B 8.7.1 RTC_STATUS/RTC_CTRL_1/RTC_RESET_STATUS "
             "after power-up");
}

/*
 * B-PMIC-31.  8.3.10.2.2: TC registers are written while the RTC is
 * stopped; STOP_RTC = 1 runs it, RTC_STATUS.RUN shows it; seconds count in
 * BCD; STOP_RTC = 0 freezes it again.
 */
static void test_rtc_run_stop(void)
{
    QTestState *qts = pm_start();

    rtc_set(qts, 0x36, 0x54, 0x10, 0x05, 0x09, 0x08);
    CKH(rtc_hms(qts), 0x105436);
    CKH(rtc_ymd(qts), 0x080905);
    CKH(pm_rd(qts, RTC_STATUS) & 0x02, 0x00);
    rtc_run(qts);
    qtest_clock_step(qts, 10 * MS);
    CKH(pm_rd(qts, RTC_STATUS) & 0x02, 0x02);
    qtest_clock_step(qts, 3 * SEC + 500 * MS);
    CKH(rtc_hms(qts), 0x105439);
    qtest_clock_step(qts, 1 * SEC);
    CKH(rtc_hms(qts), 0x105440);                     /* BCD carry */
    pm_wrm(qts, RTC_CTRL_1, 0x00, 0xfe);
    qtest_clock_step(qts, 10 * MS);
    CKH(pm_rd(qts, RTC_STATUS) & 0x02, 0x00);
    qtest_clock_step(qts, 5 * SEC);
    CKH(rtc_hms(qts), 0x105440);
    b_ck_end(qts, "SLVSEA7B 8.3.10.2: RTC runs with STOP_RTC=1, BCD time");
}

/*
 * B-PMIC-32.  8.3.10.2 calendar ranges: minute, hour, day, month and year
 * carries; 30/31-day months; February 28 or 29 by the leap rule ("Year
 * divisible by four").
 */
static void test_rtc_calendar(void)
{
    QTestState *qts = pm_start();
    static const struct { uint8_t d, mo, y; uint32_t next; } t[] = {
        { 0x31, 0x12, 0x25, 0x260101 },   /* year carry */
        { 0x30, 0x04, 0x25, 0x250501 },   /* 30-day month */
        { 0x30, 0x07, 0x25, 0x250731 },   /* 31-day month */
        { 0x28, 0x02, 0x25, 0x250301 },   /* common year */
        { 0x28, 0x02, 0x24, 0x240229 },   /* leap year */
        { 0x29, 0x02, 0x24, 0x240301 },
        { 0x09, 0x09, 0x29, 0x290910 },   /* BCD day carry */
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        rtc_set(qts, 0x58, 0x59, 0x23, t[i].d, t[i].mo, t[i].y);
        rtc_run(qts);
        qtest_clock_step(qts, 3 * SEC);
        if (rtc_ymd(qts) != t[i].next || rtc_hms(qts) != 0x000001) {
            b_note(" 23:59:58 on %02x-%02x-%02x +3 s: date %06x time %06x, "
                   "TI %06x 000001", t[i].y, t[i].mo, t[i].d, rtc_ymd(qts),
                   rtc_hms(qts), t[i].next);
        }
    }
    b_ck_end(qts, "SLVSEA7B 8.3.10.2 calendar carries and leap years");
}

/*
 * B-PMIC-33.  RTC_CTRL_1.MODE_12_24 = 1 and RTC_HOURS.PM_NAM: "Hour value
 * ... ranges from 1 to 12 in AM or PM mode" (Table 8-7 example: 10H54M36S
 * PM reads RTC_HOURS with PM set); 11:59:59 PM rolls to 12:00:00 AM and
 * the next day.  (Steps of whole seconds: the count of second ticks is
 * then the same whatever the phase of the 32-kHz divider, which TI's text
 * does not say a stop resets.)
 */
static void test_rtc_12h(void)
{
    QTestState *qts = pm_start();

    pm_wrm(qts, RTC_CTRL_1, 0x08, 0xf7);
    rtc_set(qts, 0x58, 0x59, 0x80 | 0x11, 0x05, 0x09, 0x08);
    rtc_run(qts);
    qtest_clock_step(qts, 3 * SEC);
    CKH(rtc_hms(qts), 0x120001);                     /* 12:00:01 AM */
    CKH(rtc_ymd(qts), 0x080906);
    rtc_set(qts, 0x58, 0x59, 0x11, 0x05, 0x09, 0x08);   /* 11:59:58 AM */
    rtc_run(qts);
    qtest_clock_step(qts, 3 * SEC);
    CKH(rtc_hms(qts), 0x920001);                     /* 12:00:01 PM */
    rtc_set(qts, 0x58, 0x59, 0x80 | 0x12, 0x05, 0x09, 0x08);
    rtc_run(qts);
    qtest_clock_step(qts, 3 * SEC);
    CKH(rtc_hms(qts), 0x810001);                     /* 01:00:01 PM */
    b_ck_end(qts, "SLVSEA7B 8.3.10.2 12-hour mode with PM_NAM");
}

/*
 * B-PMIC-34.  8.3.10.2.1 shadowed read: RTC_V_OPT = 1 selects the static
 * shadow registers; writing GET_TIME = 1 copies the running time into
 * them; they then hold while the RTC goes on, until GET_TIME is re-asserted
 * (rtc-tps6594.c tps6594_rtc_read_time: clear GET_TIME, set it, read).
 */
static void test_rtc_get_time(void)
{
    QTestState *qts = pm_start();

    rtc_set(qts, 0x10, 0x20, 0x08, 0x15, 0x06, 0x24);
    rtc_run(qts);
    qtest_clock_step(qts, 2 * SEC + 500 * MS);
    pm_wrm(qts, RTC_CTRL_1, 0x80, 0x3f);             /* RTC_V_OPT, GET=0 */
    pm_wrm(qts, RTC_CTRL_1, 0x40, 0xbf);             /* GET_TIME */
    CKH(rtc_hms(qts), 0x082012);
    qtest_clock_step(qts, 5 * SEC);
    CKH(rtc_hms(qts), 0x082012);                     /* frozen copy */
    pm_wrm(qts, RTC_CTRL_1, 0x00, 0xbf);
    pm_wrm(qts, RTC_CTRL_1, 0x40, 0xbf);
    CKH(rtc_hms(qts), 0x082017);
    pm_wrm(qts, RTC_CTRL_1, 0x00, 0x3f);             /* dynamic again */
    qtest_clock_step(qts, 1 * SEC);
    CKH(rtc_hms(qts), 0x082018);
    b_ck_end(qts, "SLVSEA7B 8.3.10.2.1 GET_TIME/RTC_V_OPT shadow registers");
}

/*
 * B-PMIC-35.  8.3.10.4 TIMER interrupt: "generated when the periodic time
 * ... set in the EVERY bits ... is reached", enabled by IT_TIMER;
 * RTC_STATUS.TIMER is W1C; INT_STARTUP.RTC_INT "cleared automatically when
 * ALARM and TIMER interrupts are cleared"; INT_TOP.STARTUP_INT; nINT.
 */
static void test_rtc_timer_int(void)
{
    QTestState *qts = pm_start();

    pm_stay_active(qts);
    nint_prime(qts);
    rtc_set(qts, 0x57, 0x59, 0x02, 0x05, 0x09, 0x08);
    pm_wr(qts, RTC_INTERRUPTS, 0x04);                /* every second */
    rtc_run(qts);
    qtest_clock_step(qts, 1 * SEC + 500 * MS);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x20);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, ST_RTC_INT);
    CKH(pm_rd(qts, INT_TOP) & TOP_STARTUP, TOP_STARTUP);
    CKT(nint_active(qts));
    pm_wr(qts, INT_STARTUP, ST_RTC_INT);             /* RTC_INT is RO */
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, ST_RTC_INT);
    pm_wr(qts, RTC_INTERRUPTS, 0x05);                /* every minute */
    pm_wr(qts, RTC_STATUS, 0x20);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x00);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, 0x00);
    CKT(!nint_active(qts));
    /* 02:59:58.5 now; "every hour at 2:59, the first interrupt occurs at
     * 3:00": the minute boundary 03:00:00 */
    qtest_clock_step(qts, 1 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x00);
    qtest_clock_step(qts, 1 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x20);
    pm_wr(qts, RTC_STATUS, 0x20);
    qtest_clock_step(qts, 30 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x00);
    qtest_clock_step(qts, 30 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x20);
    /* IT_TIMER = 0: no further timer interrupt */
    pm_wr(qts, RTC_INTERRUPTS, 0x00);
    pm_wr(qts, RTC_STATUS, 0x20);
    qtest_clock_step(qts, 61 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x20, 0x00);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.10.4 RTC timer interrupt");
}

/*
 * B-PMIC-36.  8.3.10.3/8.3.10.4 ALARM interrupt: "generated when the
 * configured date or time in the corresponding ALARM registers is
 * reached", enabled by IT_ALARM; RTC_STATUS.ALARM W1C (rtc-tps6594.c sets
 * the six alarm registers, then IT_ALARM).
 */
static void test_rtc_alarm_int(void)
{
    QTestState *qts = pm_start();
    const uint8_t alarm[6] = { 0x05, 0x00, 0x03, 0x05, 0x09, 0x08 };

    pm_stay_active(qts);
    rtc_set(qts, 0x58, 0x59, 0x02, 0x05, 0x09, 0x08);
    CKT(bi2c_write_n(qts, PM_BUS, PM_ADDR, ALARM_SECONDS, alarm, 6));
    pm_wr(qts, RTC_INTERRUPTS, 0x08);
    rtc_run(qts);
    qtest_clock_step(qts, 5 * SEC + 500 * MS);       /* 03:00:03 */
    CKH(pm_rd(qts, RTC_STATUS) & 0x40, 0x00);
    qtest_clock_step(qts, 2 * SEC);                  /* 03:00:05 */
    CKH(pm_rd(qts, RTC_STATUS) & 0x40, 0x40);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, ST_RTC_INT);
    pm_wr(qts, RTC_STATUS, 0x40);
    CKH(pm_rd(qts, RTC_STATUS) & 0x40, 0x00);
    CKH(pm_rd(qts, INT_STARTUP) & ST_RTC_INT, 0x00);
    /* IT_ALARM = 0: reaching the alarm time sets nothing */
    rtc_set(qts, 0x03, 0x00, 0x03, 0x05, 0x09, 0x08);
    pm_wr(qts, RTC_INTERRUPTS, 0x00);
    rtc_run(qts);
    qtest_clock_step(qts, 4 * SEC);
    CKH(pm_rd(qts, RTC_STATUS) & 0x40, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.10.3/8.3.10.4 RTC alarm interrupt");
}

/*
 * B-PMIC-37.  8.3.10.2 ROUND_30S: "TC values are set to the closest minute
 * value at the next second.  The ROUND_30S bit is automatically cleared":
 * 10:59:45 -> 11:00:00, 10:59:29 -> 10:59:00.
 */
static void test_rtc_round_30s(void)
{
    QTestState *qts = pm_start();

    rtc_set(qts, 0x45, 0x59, 0x10, 0x05, 0x09, 0x08);
    rtc_run(qts);
    qtest_clock_step(qts, 100 * MS);
    pm_wrm(qts, RTC_CTRL_1, 0x02, 0xfd);
    CKH(pm_rd(qts, RTC_CTRL_1) & 0x02, 0x02);    /* until the next second */
    qtest_clock_step(qts, 1 * SEC);
    CKH(rtc_hms(qts), 0x110000);
    CKH(pm_rd(qts, RTC_CTRL_1) & 0x02, 0x00);
    qtest_quit(qts);
    qts = pm_start();
    rtc_set(qts, 0x29, 0x59, 0x10, 0x05, 0x09, 0x08);
    rtc_run(qts);
    qtest_clock_step(qts, 100 * MS);
    pm_wrm(qts, RTC_CTRL_1, 0x02, 0xfd);
    qtest_clock_step(qts, 1 * SEC);
    CKH(rtc_hms(qts), 0x105900);
    b_ck_end(qts, "SLVSEA7B 8.3.10.2 ROUND_30S");
}

/*
 * B-PMIC-38.  8.3.10.5 drift compensation: with AUTO_COMP "the process
 * happens after the first second of each hour.  The time between second 1
 * to second 2 (T_ADJ) is adjusted ... (32768 - COMP_REG) / 32768".
 * COMP_REG = 0x4000: that second lasts 0.5 s; COMP_REG = 0xC000 (-16384):
 * 1.5 s; without AUTO_COMP: 1 s.  Each measurement starts a fresh machine,
 * RTC started from power-up.
 */
static uint32_t rtc_comp_run(uint8_t msb, bool auto_comp, int64_t ns)
{
    QTestState *qts = pm_start();
    uint32_t t;

    rtc_set(qts, 0x00, 0x00, 0x04, 0x05, 0x09, 0x08);
    pm_wr(qts, RTC_COMP_LSB, 0x00);
    pm_wr(qts, RTC_COMP_MSB, msb);
    if (auto_comp) {
        pm_wrm(qts, RTC_CTRL_1, 0x04, 0xfb);
    }
    rtc_run(qts);
    qtest_clock_step(qts, ns);
    t = rtc_hms(qts);
    qtest_quit(qts);
    return t;
}

static void test_rtc_compensation(void)
{
    QTestState *qts = pm_start();

    CKH(rtc_comp_run(0x40, false, 1750 * MS), 0x040001);
    CKH(rtc_comp_run(0x40, true, 1250 * MS), 0x040001);
    CKH(rtc_comp_run(0x40, true, 1750 * MS), 0x040002);  /* 0.5 s second */
    CKH(rtc_comp_run(0xc0, true, 2250 * MS), 0x040001);  /* 1.5 s second */
    CKH(rtc_comp_run(0xc0, true, 2750 * MS), 0x040002);
    CKH(rtc_comp_run(0xc0, true, 3750 * MS), 0x040003);  /* only that one */
    b_ck_end(qts, "SLVSEA7B 8.3.10.5 RTC drift compensation of second 1 of "
             "each hour");
}

/*
 * B-PMIC-39.  A machine reset starts the PMIC again through INIT: the
 * registers that are not in the RTC domain are reset and reloaded from NVM,
 * the user registers are unlocked (8.4.1.1.1, 8.6.4.2), the device comes up
 * in ACTIVE.  (Whether QEMU's reset is a supply cycle that also resets the
 * RTC domain, 8.4.1.7, is not something TI's text can decide.)
 */
static void test_system_reset(void)
{
    QTestState *qts = pm_start();

    pm_wr(qts, BUCK1_VOUT_2, 0x12);
    pm_wr(qts, SCRATCH_PAD_REG_2, 0x34);
    pm_wr(qts, MASK_BUCK1_2, 0x11);
    pm_wr(qts, REGISTER_LOCK, 0x00);
    qtest_system_reset(qts);
    bi2c_init(qts, BI2C_WKUP0);
    CKH(pm_rd(qts, BUCK1_VOUT_2), 0x73);
    CKH(pm_rd(qts, MASK_BUCK1_2), 0x00);
    CKH(pm_rd(qts, REGISTER_LOCK) & 1, 0);
    CKH(nrst(qts), STAT_NRSTOUT_SOC_IN | STAT_NRSTOUT_IN);
    b_ck_end(qts, "SLVSEA7B 8.4.1.1.1: the LDOVINT registers reload from NVM "
             "at start-up");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(name, fn) qtest_add_func("/board-indep/pmic/" name, fn)
    T("reg/ids", test_ids);
    T("reg/nvm-defaults", test_nvm_defaults);
    T("reg/rw", test_rw_registers);
    T("reg/ro", test_ro_registers);
    T("reg/no-adr-err-without-crc", test_no_adr_err_without_crc);
    T("reg/auto-increment", test_auto_increment);
    T("reg/pages", test_pages);
    T("reg/register-lock", test_register_lock);
    T("int/startup", test_startup_ints);
    T("int/hierarchy-w1c", test_int_hierarchy_w1c);
    T("int/mask", test_int_mask);
    T("gpio/in", test_gpio_in);
    T("gpio/out", test_gpio_out);
    T("fsm/active-after-power-up", test_active_after_power_up);
    T("fsm/nsleep-mcu-only", test_nsleep_mcu_only);
    T("fsm/nsleep-masked", test_nsleep_masked);
    T("fsm/enable-pin", test_enable_pin);
    T("fsm/enable-mask", test_enable_mask);
    T("fsm/i2c-triggers", test_i2c_triggers);
    T("fsm/standby-wkup", test_standby_wkup);
    T("fsm/lp-standby-wkup", test_lp_standby_wkup);
    T("fsm/soft-reboot", test_soft_reboot);
    T("fsm/recov-cnt", test_recov_cnt);
    T("esm/level-full", test_esm_level_full);
    T("esm/level-recover", test_esm_level_recover);
    T("esm/level-no-delay2", test_esm_level_no_delay2);
    T("esm/config-lock", test_esm_config_lock);
    T("esm/not-started-and-mask", test_esm_not_started_and_mask);
    T("esm/pwm-counter", test_esm_pwm_counter);
    T("esm/soc-level", test_esm_soc_level);
    T("rtc/reset-state", test_rtc_reset_state);
    T("rtc/run-stop", test_rtc_run_stop);
    T("rtc/calendar", test_rtc_calendar);
    T("rtc/12h", test_rtc_12h);
    T("rtc/get-time", test_rtc_get_time);
    T("rtc/timer-int", test_rtc_timer_int);
    T("rtc/alarm-int", test_rtc_alarm_int);
    T("rtc/round-30s", test_rtc_round_30s);
    T("rtc/compensation", test_rtc_compensation);
    T("system-reset", test_system_reset);
    return g_test_run();
}
