/*
 * TI TPS6594-Q1 power management IC, I2C register interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project, shaped after hw/gpio/tca6424.c (an I2C target with
 * a register pointer). Register offsets, reset values and access types
 * from TI's TPS6594-Q1 data sheet SLVSEA7B (February 2022), section 8.6.1
 * (pages) and 8.7 (register map); what is read and written from TI's
 * U-Boot 11.02.18 (drivers/power/pmic/tps65941.c, drivers/misc/esm_pmic.c,
 * board/ti/j784s4/evm.c) and TI's Linux 6.12.57 (drivers/mfd/tps6594-*.c
 * and its child drivers). No code taken.
 *
 * What is modelled
 * ----------------
 * A register file of 256 bytes per page. Page 0 (user registers) answers
 * at the device address, page 1 (NVM control) at address + 1. Page 4
 * (watchdog) answers at I2C2_ID on the I2C2 interface, a second I2C target
 * "tps6594-i2c2" sharing the PMIC's state (tps6594_attach_i2c2(); the EVM
 * board puts it at 0x12 on MCU_I2C0; from the command line -device
 * tps6594-i2c2,bus=...,address=...,pmic=<the tps6594's QOM path or id>)
 * while GPIO1/GPIO2 are SCL_I2C2/SDA_I2C2, as the PMIC-A NVM
 * sets them: then "I2C1 interface no longer has access to the Watchdog
 * registers" (SLVSEA7B 8.5, 8.6.1; SLVUCI2A Table 4-11 I2C2_ID 0x12,
 * Table 2-5); else page 4 answers at address + 4 (0x4c, where Linux's
 * tps6594-i2c reaches it). Pages 2 and 3 (trim, PFSM SRAM) answer
 * at address + 2, + 3, their contents stored only. The interface CRC
 * (8.5.1, 8.5.2.3): TRIGGER_I2C_2 (in ACTIVE, MCU ONLY) sets
 * SERIAL_IF_CONFIG's I2C1_SPI_CRC_EN and I2C2_CRC_EN (page 1, 1Ah; set
 * until the next INIT) and switches I2C2 off for 2 ms (SLVUCI2A Table 5-1
 * note 4); then a write is reg, data, CRC (a wrong CRC: COMM_CRC_ERR_INT /
 * I2C2_CRC_ERR_INT and no write; no CRC byte: no write, no interrupt), a
 * read returns data, CRC, one register per transfer (8.5.2.4: no
 * auto-increment with CRC). A write's first byte
 * sets the register pointer, the next bytes
 * are written with auto-increment; a read starts at the pointer and
 * auto-increments (data sheet table 8-22).
 *
 * Behaviour on top of the register file (behaviour-complete to
 * SLVSEA7B as far as an I2C model can; register by register status in
 * docs/j784s4/blocks/clocks-reset-power/model.md):
 * - interrupts (8.3.9, Table 8-6): leaves W1C, summaries computed, masks
 *   gate the setting of a bit, nINT ("nint", low while INT_TOP is
 *   non-zero) follows the latched bits, a bit whose condition is live is
 *   not cleared; fault conditions from the "fault" property set the live
 *   STAT_* bits, the interrupt and the FSM trigger of Table 8-6;
 * - the state machine (8.4.1, TI SLVUCI2A 5 for the EVM's NVM): ACTIVE,
 *   MCU_ONLY, RETENTION, PWR_SOC_ERR, STANDBY, LP_STANDBY, SAFE_RECOVERY
 *   ("fsm-state"), the NSLEEP, I2C, ENABLE/nPWRON, WKUP and RTC triggers,
 *   the error triggers, recovery with RECOV_CNT, INIT; each state's rails,
 *   reset pins ("nrstout", "nrstout-soc" from MISC_CTRL), EN_DRV and
 *   retention GPIOs, as the NVM's sequences switch them in time
 *   (SLVUCI2A Figures 5-2..5-13; triggers as levels in Table 5-1's
 *   priority, ENABLE_INT pending after INIT holding ACTIVE, the nPWRON
 *   button, LP_STANDBY without I2C); "power-off" high while the SoC is
 *   unpowered (STANDBY, LP_STANDBY, RETENTION, SAFE without recovery) after
 *   the power-down, low when a power-up starts; "mcu-pwr"
 *   and "soc-pwr" high while the MCU / SoC rail group is on (the sleep
 *   area's board code: the SoC's wake); the RTC alarm and timer are ON
 *   requests (out of MCU ONLY and RETENTION too, SLVUCI2A Table 5-1 15);
 *   WKUP pins wake on an unmasked rising or falling edge (8.4.1.2.4.4);
 * - warm resets (ESM, watchdog): RECOV_CNT + 1 (above RECOV_CNT_THR:
 *   SAFE_RECOVERY for good, RECOV_CNT_INT), FORCE_EN_DRV_LOW (ENABLE_DRV
 *   cleared), the resets low for 2 ms; a machine reset the board asks for
 *   from nRSTOUT, or one while the PMIC holds a reset pin low, leaves the
 *   PMIC as it is; any other in a stuck SAFE_RECOVERY is its power cycle;
 * - ENABLE_DRV (8.7.1.193, 8.7.1.141/150): the write of 1 refused with
 *   FORCE_EN_DRV_LOW, with WD_EN unless the watchdog is out of the Long
 *   Window with WD_FIRST_OK and WD_FAIL_CNT <= WD_FAIL_TH, and per
 *   enabled ESM unless started without RST_INT (and FAIL_INT with ENDRV);
 * - the watchdog (8.3.11): Long Window, trigger and Q&A modes, windows,
 *   events, counters, WD_FAIL / WD_RST, lock;
 * - ESM level and PWM modes (8.3.12) with the error counter;
 * - GPIO1-11 (8.3.7): "gpio" in/out lines, GPIO_IN, edge interrupts,
 *   alternate functions ("gpio" in, "gpio-out"); ENABLE pin "enable";
 * - the RTC alarm and timer interrupts (8.3.10.4);
 * - REGISTER_LOCK (8.6.4.2), COMM_ADR_ERR_INT only with the interface
 *   CRC on (Table 8-6 note 5); reserved LDO1-3 VSET codes raise the
 *   LDO's OV / UV interrupt (8.3.2.2); SEL_EXT_CLK without a clock on
 *   SYNCCLKIN raises EXT_CLK_INT / EXT_CLK_STAT (8.3.2.1.10).
 * RTC_STATUS bits 7:5 are write-1-to-clear and RUN follows RTC_CTRL_1
 * STOP_RTC (1 = running).
 *
 * The RTC counts: while STOP_RTC is 1 its BCD calendar (RTC_SECONDS ..
 * RTC_WEEKS) is QEMU's RTC time plus an offset, as hw/rtc/ds1338.c does
 * (so -rtc base= and clock= apply, vmstate carries the offset); STOP_RTC
 * 0 freezes it in the registers, where writes set it; writes while it
 * counts set that field. GET_TIME 0 -> 1 latches the calendar into the
 * shadow registers, which time reads return when RTC_V_OPT is 1 (else the
 * live counter); MODE_12_24 selects 12-hour reads and writes with PM_NAM;
 * ROUND_30S rounds to the closest minute at the next second (reading 1
 * until then), then clears (8.3.10.2). Reset leaves it frozen at 0 (data
 * sheet); property rtc-running (default off; the EVM machine's
 * pmic-rtc-running) starts it at QEMU's RTC time. AUTO_COMP shortens or
 * lengthens second 1 of each hour by RTC_COMP / 32768 s (8.3.10.5);
 * SET_32_COUNTER is logged as unimplemented.
 *
 * The fields the data sheet calls "default from NVM" reset to the NVM of
 * the EVM's PMIC-A, a TPS6594133A-Q1 (TI SLVUCI2A, tables 4-2 to 4-11;
 * see tps6594_nvm[]), with the regulator enables as the TO_ACTIVE sequence
 * leaves them: DEV_REV 0x82, NVM_CODE_1/2 0x3a/0x05, the rails' VOUT,
 * CTRL, CONF and PG windows, GPIO and NPWRON configuration. The VOUTs are
 * the pmic@48 regulator constraints of TI's EVM device tree too (with 0,
 * LDO selector 0 is no voltage and Linux's tps6594-regulator fails).
 *
 * Reset domains (data sheet 8.4.1.7): the first device reset is the
 * power-on reset and clears every register; a later one (a guest or
 * monitor reset of the machine, with the PMIC's reset pins high) keeps
 * the LDOVRTC (RTC domain) bits listed in tps6594_rtc_domain[] and the
 * RTC's count; the LDOVINT registers are reset (on a board an SoC reset
 * does not touch the PMIC: limit). A machine reset the PMIC causes (one
 * of its reset pins low) resets nothing in it.
 *
 * Board wiring: a machine connects the lines in C (j784s4-evm.c); a board
 * given as configuration uses -device tps6594 (bus, address = I2C1_ID),
 * -device tps6594-i2c2 (see above) and gpio-wire for the lines: "nint"
 * out (SLVSEA7B Tables 6-1, 6-2: nINT open drain, active low; high is
 * released), "nrstout" and "nrstout-soc" out, "enable" in (ENABLE/
 * nPWRON), "gpio" in and "gpio-out" for GPIO1-11, "nerr-mcu"/"nerr-soc"
 * in. The SoC has no input for MCU_PORz or PORz: what nRSTOUT does to the
 * SoC stays the machine's (j784s4_evm_pmic_nrstout()).
 *
 * Not modelled: the SPI interface and its CRC, the analog
 * outputs (voltages, PG windows, ramps), the 32 kHz
 * counter and compensation, deglitch times, NVM loading, SPMI.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bcd.h"
#include "qemu/cutils.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/tps6594.h"
#include "migration/vmstate.h"
#include "system/rtc.h"
#include "system/system.h"
#include "qemu/timer.h"
#include "trace.h"

/* Page 0 */
/* Per register of SLVSEA7B 8.7: name, reset, read-only field mask, unimp. */
typedef struct TPS6594RegInfo {
    const char *name;
    uint8_t reset;
    uint8_t ro;
    bool unimp;
} TPS6594RegInfo;

#include "tps6594-regs.c.inc"

#define R_DEV_REV           0x01
#define R_NVM_CODE_1        0x02
#define R_NVM_CODE_2        0x03
#define R_LDO1_VOUT         0x23
#define R_RTC_RESET_STATUS  0xc8
#define R_GPIO_IN_1         0x3f
#define R_GPIO_IN_2         0x40
#define R_INT_TOP           0x5a
#define R_INT_BUCK          0x5b
#define R_INT_BUCK1_2       0x5c
#define R_INT_BUCK3_4       0x5d
#define R_INT_BUCK5         0x5e
#define R_INT_LDO_VMON      0x5f
#define R_INT_LDO1_2        0x60
#define R_INT_LDO3_4        0x61
#define R_INT_VMON          0x62
#define R_INT_GPIO          0x63
#define R_INT_GPIO1_8       0x64
#define R_INT_STARTUP       0x65
#define R_INT_MISC          0x66
#define R_INT_MODERATE_ERR  0x67
#define R_INT_SEVERE_ERR    0x68
#define R_INT_FSM_ERR       0x69
#define INT_FSM_ERR_LATCHED 0x0f    /* bits 3:0 W1C, 7:4 summaries */
#define R_INT_COMM_ERR      0x6a
#define COMM_CRC_ERR        (1 << 1)    /* COMM_CRC_ERR_INT (I2C1) */
#define COMM_ADR_ERR        (1 << 3)    /* COMM_ADR_ERR_INT (I2C1) */
#define COMM_I2C2_CRC_ERR   (1 << 5)    /* I2C2_CRC_ERR_INT */
#define COMM_I2C2_ADR_ERR   (1 << 7)    /* I2C2_ADR_ERR_INT */
#define R_P1_SERIAL_IF_CONFIG   0x1a    /* page 1 */
#define SERIAL_IF_I2C1_CRC_EN   (1 << 1)
#define SERIAL_IF_I2C2_CRC_EN   (1 << 2)
#define R_INT_READBACK_ERR  0x6b
#define R_INT_ESM           0x6c
#define R_WD_ERR_STATUS     0x08    /* page 4 */
#define R_MASK_ESM          0x59
/* ESM_MCU at 0x8f.., ESM_SOC at 0x98..: START, DELAY1, DELAY2, MODE_CFG */
#define R_ESM_START(x)      ((x) ? 0x98 : 0x8f)
#define R_ESM_DELAY1(x)     (R_ESM_START(x) + 1)
#define R_ESM_DELAY2(x)     (R_ESM_START(x) + 2)
#define R_ESM_MODE_CFG(x)   (R_ESM_START(x) + 3)
#define ESM_MODE_EN         (1 << 6)
#define ESM_MODE_PWM        (1 << 7)
#define ESM_MODE_ENDRV      (1 << 5)
#define R_ENABLE_DRV_REG    0x80
#define ENABLE_DRV_STAT_FORCE_LOW (1 << 3)
/* INT_ESM / MASK_ESM: MCU RST 5, FAIL 4, PIN 3; SOC RST 2, FAIL 1, PIN 0 */
#define ESM_PIN(x)          ((x) ? 1 << 0 : 1 << 3)
#define ESM_FAIL(x)         ((x) ? 1 << 1 : 1 << 4)
#define ESM_RST(x)          ((x) ? 1 << 2 : 1 << 5)
#define ESM_DEGLITCH_NS     (15 * SCALE_US)
#define ESM_DELAY_STEP_NS   (2048 * SCALE_US)
#define NRST_MCU            (1 << 0)    /* nRSTOUT low */
#define NRST_SOC            (1 << 1)    /* nRSTOUT_SOC low */
#define NRST_PULSE_NS       (200 * SCALE_US)

/*
 * The LDOVRTC (RTC domain) register bits, data sheet SLVSEA7B 8.4.1.7
 * and 8.4.1.1.1: kept until a power-on reset (here: QEMU's start, the
 * first device reset), not cleared by a guest reset. Page, register,
 * bits; field positions from 8.7.
 */
static const struct {
    uint8_t page, reg, mask;
} tps6594_rtc_domain[] = {
    { 0, 0x33, 0xef },  /* GPIO3_CONF but GPIO3_DEGLITCH_EN */
    { 0, 0x34, 0xef },  /* GPIO4_CONF but GPIO4_DEGLITCH_EN */
    { 0, 0x3c, 0xee },  /* NPWRON_CONF but ENABLE_DEGLITCH_EN, NRSTOUT_OD */
    { 0, 0x4f, 0x0c },  /* MASK_GPIO1_8_FALL: GPIO3/4_FALL_MASK */
    { 0, 0x50, 0x0c },  /* MASK_GPIO1_8_RISE: GPIO3/4_RISE_MASK */
    { 0, 0x52, 0x13 },  /* MASK_STARTUP: FSD, ENABLE, NPWRON_START_MASK */
    { 0, 0x54, 0x20 },  /* MASK_MODERATE_ERR: NPWRON_LONG_MASK */
    { 0, 0x65, 0x10 },  /* INT_STARTUP: FSD_INT */
    { 0, 0x67, 0x29 },  /* INT_MODERATE_ERR: NPWRON_LONG, RECOV_CNT, TSD_ORD */
    { 0, 0x68, 0x07 },  /* INT_SEVERE_ERR: PFSM_ERR, VCCA_OVP, TSD_IMM */
    { 0, 0x6c, 0x24 },  /* INT_ESM: ESM_MCU_RST_INT, ESM_SOC_RST_INT */
    { 4, R_WD_ERR_STATUS, 0x81 },   /* WD_RST, WD_LONGWIN_TIMEOUT_INT */
};
/* RTC_SECONDS..RTC_RESET_STATUS, SCRATCH_PAD_REG_1-4, PFSM_DELAY_REG_1-4 */
#define R_RTC_DOMAIN_FIRST  0xb5
#define R_RTC_DOMAIN_LAST   0xd0
#define R_STAT_FIRST        0x6d
#define R_STAT_LAST         0x77
#define R_ENABLE_DRV_STAT   0x82
#define R_FSM_I2C_TRIGGERS  0x85
#define R_RTC_SECONDS       0xb5
#define R_RTC_HOURS         0xb7
#define R_RTC_WEEKS         0xbb
#define R_RTC_CTRL_1        0xc2
#define R_RTC_STATUS        0xc4
#define R_RTC_INTERRUPTS    0xc5

#define INT_GPIO_GPIO1_8    (1 << 3)
#define RTC_CTRL_1_STOP_RTC (1 << 0)    /* 1 = running */
#define RTC_CTRL_1_ROUND_30S (1 << 1)
#define RTC_CTRL_1_AUTO_COMP (1 << 2)
#define RTC_CTRL_1_MODE_12_24 (1 << 3)  /* 1 = 12 hours (PM_NAM in bit 7) */
#define RTC_CTRL_1_SET_32_COUNTER (1 << 5)
#define RTC_CTRL_1_GET_TIME (1 << 6)
#define RTC_CTRL_1_RTC_V_OPT (1 << 7)   /* 1 = time reads give the latch */
#define RTC_HOURS_PM_NAM    (1 << 7)
#define RTC_INT_IT_TIMER    (1 << 2)
#define RTC_INT_IT_ALARM    (1 << 3)
#define RTC_TIME_REGS       (R_RTC_WEEKS - R_RTC_SECONDS + 1)
#define RTC_STATUS_RUN      (1 << 1)
#define RTC_STATUS_W1C      0xe0
#define RTC_STATUS_ALARM    (1 << 6)
#define RTC_STATUS_TIMER    (1 << 5)
#define INT_STARTUP_RTC     (1 << 2)
#define R_ALARM_SECONDS     0xbc
#define R_ALARM_YEARS       0xc1
#define R_RTC_CTRL_2        0xc3
#define RTC_CTRL_2_FIRST_STARTUP_DONE (1 << 7)
#define RTC_CTRL_2_LP_STANDBY_SEL (1 << 3)

#define R_BUCK1_CTRL        0x04
#define R_LDO1_CTRL         0x1d
#define R_VCCA_VMON_CTRL    0x2b
#define R_GPIO1_CONF        0x31
#define R_NPWRON_CONF       0x3c
#define R_GPIO_OUT_1        0x3d
#define R_GPIO_OUT_2        0x3e
#define R_RAIL_SEL_1        0x41
#define R_FSM_TRIG_SEL_1    0x44
#define R_FSM_TRIG_SEL_2    0x45
#define R_FSM_TRIG_MASK_2   0x47
#define R_FSM_TRIG_MASK_3   0x48
#define R_MASK_GPIO1_8_FALL 0x4f
#define R_MASK_GPIO1_8_RISE 0x50
#define R_MASK_GPIO9_11     0x51
#define R_CONFIG_1          0x7d
#define CONFIG_1_EN_ILIM_FSM_CTRL (1 << 5)
#define R_MISC_CTRL         0x81
#define MISC_NRSTOUT        (1 << 0)
#define MISC_NRSTOUT_SOC    (1 << 1)
#define MISC_LPM_EN         (1 << 2)
#define MISC_SEL_EXT_CLK    (1 << 5)
#define TPS6594_FAULT_EXT_CLK 42        /* tps6594_faults_other[4] */
#define MISC_CLKMON_AMUX    0x18
#define R_RECOV_CNT_REG_1   0x83
#define R_RECOV_CNT_REG_2   0x84
#define R_FSM_NSLEEP_TRIGGERS 0x86
#define R_ESM_ERR_CNT(x)    (R_ESM_START(x) + 8)
#define R_ESM_HMAX(x)       (R_ESM_START(x) + 4)
#define R_ESM_HMIN(x)       (R_ESM_START(x) + 5)
#define R_ESM_LMAX(x)       (R_ESM_START(x) + 6)
#define R_ESM_LMIN(x)       (R_ESM_START(x) + 7)
#define ESM_PWM_STEP_NS     (15 * SCALE_US)
#define R_REGISTER_LOCK     0xa1
#define REGISTER_UNLOCK_KEY 0x9b
#define R_SOFT_REBOOT_REG   0xab
/* page 4 */
#define R_WD_ANSWER_REG     0x01
#define R_WD_QUESTION_ANSW_CNT 0x02
#define R_WD_WIN1_CFG       0x03
#define R_WD_WIN2_CFG       0x04
#define R_WD_LONGWIN_CFG    0x05
#define R_WD_MODE_REG       0x06
#define WD_PWRHOLD          (1 << 2)
#define WD_MODE_SELECT      (1 << 1)    /* 1 = Q&A */
#define WD_RETURN_LONGWIN   (1 << 0)
#define R_WD_QA_CFG         0x07
#define R_WD_THR_CFG        0x09
#define WD_RST_EN           (1 << 7)
#define WD_EN               (1 << 6)
#define R_WD_FAIL_CNT_REG   0x0a
#define WD_BAD_EVENT        (1 << 6)
#define WD_FIRST_OK         (1 << 5)
/* WD_ERR_STATUS bits */
#define WD_RST_INT          (1 << 7)
#define WD_FAIL_INT         (1 << 6)
#define WD_ANSW_ERR         (1 << 5)
#define WD_SEQ_ERR          (1 << 4)
#define WD_ANSW_EARLY       (1 << 3)
#define WD_TRIG_EARLY       (1 << 2)
#define WD_TIMEOUT          (1 << 1)
#define WD_LONGWIN_TIMEOUT_INT (1 << 0)
/* INT_FSM_ERR leaf bits */
#define FSM_IMM_SHUTDOWN    (1 << 0)
#define FSM_ORD_SHUTDOWN    (1 << 1)
#define FSM_MCU_PWR_ERR     (1 << 2)
#define FSM_SOC_PWR_ERR     (1 << 3)
/* rails: 0-4 BUCK1-5, 5-8 LDO1-4 */
#define TPS6594_RAILS       9
#define PIN_ENABLE          11      /* pin_* bit of the ENABLE/NPWRON pin */

/*
 * 8.6.1: pages 0-3 at I2C1_ID + 0..3 (page 4 see the file's header).
 * Pages 2 and 3 (trim, PFSM program SRAM) acknowledge; their contents are
 * not modelled: stored as written, as page 1's.
 */
/* HW-VERIFY(pmic): PMIC-A acknowledges its addresses 0x4a and 0x4b (pages 2 and 3) in normal operation and a read there returns what was written, 00h before; TI: SLVSEA7B 8.6.1 gives each page its own address, 8.6.2 says page 1 is protected in the normal functional mode, silent on reads and writes of pages 2 and 3; check: in U-Boot on the EVM i2c dev 0; i2c probe lists 4a and 4b; i2c md 0x4a 0 10 */
static bool tps6594_page_answers(int page)
{
    return page >= 0 && page <= 4;
}

static bool tps6594_is_int_leaf(uint8_t reg)
{
    switch (reg) {
    case R_INT_BUCK1_2 ... R_INT_BUCK5:
    case R_INT_LDO1_2 ... R_INT_VMON:
    case R_INT_GPIO1_8 ... R_INT_ESM:
        return true;
    default:
        return false;
    }
}

static void tps6594_update_int(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    uint8_t top = 0;

    r[R_INT_BUCK] = (r[R_INT_BUCK1_2] ? 1 : 0) | (r[R_INT_BUCK3_4] ? 2 : 0) |
                    (r[R_INT_BUCK5] ? 4 : 0);
    r[R_INT_LDO_VMON] = (r[R_INT_LDO1_2] ? 1 : 0) |
                        (r[R_INT_LDO3_4] ? 2 : 0) | (r[R_INT_VMON] ? 4 : 0);
    r[R_INT_GPIO] = (r[R_INT_GPIO] & ~INT_GPIO_GPIO1_8) |
                    (r[R_INT_GPIO1_8] ? INT_GPIO_GPIO1_8 : 0);

    /*
     * 8.7.1.88 INT_STARTUP bit 2 RTC_INT (R): "RTC_STATUS register has
     * pending interrupt", cleared when ALARM and TIMER are cleared.
     */
    r[R_INT_STARTUP] = (r[R_INT_STARTUP] & ~INT_STARTUP_RTC) |
        ((r[R_RTC_STATUS] & (RTC_STATUS_ALARM | RTC_STATUS_TIMER)) ?
         INT_STARTUP_RTC : 0);

    top |= r[R_INT_BUCK] ? 1 << 0 : 0;
    top |= r[R_INT_LDO_VMON] ? 1 << 1 : 0;
    top |= r[R_INT_GPIO] ? 1 << 2 : 0;
    top |= r[R_INT_STARTUP] ? 1 << 3 : 0;
    top |= r[R_INT_MISC] ? 1 << 4 : 0;
    top |= r[R_INT_MODERATE_ERR] ? 1 << 5 : 0;
    top |= r[R_INT_SEVERE_ERR] ? 1 << 6 : 0;
    /*
     * Data sheet 8.7.1.99: INT_FSM_ERR bits 7:4 (WD_INT, ESM_INT,
     * READBACK_ERR_INT, COMM_ERR_INT) are read-only summaries of
     * WD_ERR_STATUS (page 4), INT_ESM, INT_READBACK_ERR and INT_COMM_ERR;
     * bits 3:0 are latched W1C. 8.7.1.84: INT_TOP bit 7 FSM_ERR_INT is
     * set while INT_FSM_ERR has a pending bit.
     */
    r[R_INT_FSM_ERR] = (r[R_INT_FSM_ERR] & INT_FSM_ERR_LATCHED) |
                       /* 8.7.1.99: WD_RST_INT, WD_FAIL_INT, LONGWIN_TIMEOUT */
                       ((s->regs[4][R_WD_ERR_STATUS] &
                         (WD_RST_INT | WD_FAIL_INT | WD_LONGWIN_TIMEOUT_INT)) ?
                        1 << 7 : 0) |
                       (r[R_INT_ESM] ? 1 << 6 : 0) |
                       (r[R_INT_READBACK_ERR] ? 1 << 5 : 0) |
                       (r[R_INT_COMM_ERR] ? 1 << 4 : 0);
    top |= r[R_INT_FSM_ERR] ? 1 << 7 : 0;
    r[R_INT_TOP] = top;

    trace_tps6594_nint(!top);
    qemu_set_irq(s->nint, !top);
}

/*
 * Interrupt masks, data sheet SLVSEA7B 8.3.9: "When an interrupt is masked,
 * the interrupt bit is not updated when the associated event occurs, the
 * nINT line is not affected, and the event is not recorded. If an
 * interrupt is masked after the event occurred, the interrupt register bit
 * reflects the event until the bit is cleared." So a mask gates the
 * setting of a leaf bit; nINT follows the latched bits. Per leaf register
 * its mask register and the bits that have a mask (8.7: the mask
 * registers' fields; SC_INT, RTC_INT, RECOV_CNT_INT, TSD_ORD_INT and
 * INT_SEVERE_ERR have none). INT_GPIO / INT_GPIO1_8 are masked per edge.
 */
static const struct {
    uint8_t intr, mask, bits;
} tps6594_int_masks[] = {
    { R_INT_BUCK1_2, 0x49, 0xbb }, { R_INT_BUCK3_4, 0x4a, 0xbb },
    { R_INT_BUCK5, 0x4b, 0x0b }, { R_INT_LDO1_2, 0x4c, 0xbb },
    { R_INT_LDO3_4, 0x4d, 0xbb }, { R_INT_VMON, 0x4e, 0x03 },
    { R_INT_STARTUP, 0x52, 0x33 }, { R_INT_MISC, 0x53, 0x0b },
    { R_INT_MODERATE_ERR, 0x54, 0xf6 }, { R_INT_FSM_ERR, 0x56, 0x0f },
    { R_INT_COMM_ERR, 0x57, 0xab }, { R_INT_READBACK_ERR, 0x58, 0x09 },
    { R_INT_ESM, R_MASK_ESM, 0x3f },
};

static uint8_t tps6594_int_mask(TPS6594State *s, uint8_t reg)
{
    for (int i = 0; i < ARRAY_SIZE(tps6594_int_masks); i++) {
        if (tps6594_int_masks[i].intr == reg) {
            return s->regs[0][tps6594_int_masks[i].mask] &
                   tps6594_int_masks[i].bits;
        }
    }
    return 0;
}

/* An event of the PMIC sets its interrupt bit(s) unless masked. */
static void tps6594_raise(TPS6594State *s, uint8_t reg, uint8_t bits)
{
    bits &= ~tps6594_int_mask(s, reg);
    if (bits & ~s->regs[0][reg]) {
        s->regs[0][reg] |= bits;
        tps6594_update_int(s);
    }
}

/* page 4 WD_ERR_STATUS: no mask register (8.7.1.192) */
static void tps6594_raise_wd(TPS6594State *s, uint8_t bits)
{
    if (bits & ~s->regs[4][R_WD_ERR_STATUS]) {
        s->regs[4][R_WD_ERR_STATUS] |= bits;
        tps6594_update_int(s);
    }
}

/*
 * RTC (data sheet 8.7.1.157-176). The calendar counts QEMU's RTC clock
 * in ns from the moment it was started (so -rtc clock= applies, and
 * -rtc base= with rtc-running); the seconds tick at whole seconds after
 * the start, AUTO_COMP adjusts second 1 of each hour (8.3.10.5) and
 * ROUND_30S takes effect at the next second (8.3.10.2). Years are
 * 2000-2099 (BCD 00-99).
 */
static bool tps6594_rtc_running(TPS6594State *s)
{
    return s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_STOP_RTC;
}

static uint8_t tps6594_hours_to_reg(bool h12, int hour)
{
    int h;

    if (!h12) {
        return to_bcd(hour);
    }
    h = hour % 12;
    return to_bcd(h ? h : 12) | (hour >= 12 ? RTC_HOURS_PM_NAM : 0);
}

static int tps6594_hours_from_reg(bool h12, uint8_t v)
{
    int h = from_bcd(v & 0x3f);

    if (!h12) {
        return h;
    }
    return (h == 12 ? 0 : h) + (v & RTC_HOURS_PM_NAM ? 12 : 0);
}

/* RTC_SECONDS..RTC_WEEKS register values to a struct tm and a weekday. */
static void tps6594_rtc_regs_to_tm(bool h12, const uint8_t *t, struct tm *tm)
{
    memset(tm, 0, sizeof(*tm));
    tm->tm_sec = from_bcd(t[0] & 0x7f);
    tm->tm_min = from_bcd(t[1] & 0x7f);
    tm->tm_hour = tps6594_hours_from_reg(h12, t[2]);
    tm->tm_mday = from_bcd(t[3] & 0x3f);
    tm->tm_mon = from_bcd(t[4] & 0x1f) - 1;
    tm->tm_year = from_bcd(t[5]) + 100;
    tm->tm_wday = t[6] & 7;
}

/* The calendar counts in ns of rtc_clock plus rtc_offset (calendar ns
 * since 1970, UTC); compensation and ROUND_30S applied as they fall due. */
#define RTC_NS NANOSECONDS_PER_SECOND

static int64_t tps6594_rtc_comp_ns(TPS6594State *s)
{
    int16_t comp = (s->regs[0][0xc7] << 8) | s->regs[0][0xc6];

    return (int64_t)comp * RTC_NS / 32768;
}

/* AUTO_COMP adjusts second 1 of each hour (8.3.10.5): its next start */
static void tps6594_rtc_comp_rearm(TPS6594State *s, int64_t t)
{
    int64_t secs = t / RTC_NS;

    s->rtc_comp_next = (secs - secs % 3600 + 1) * RTC_NS;
    if (secs % 3600 >= 2) {
        s->rtc_comp_next += 3600 * RTC_NS;
    }
}

/*
 * HW-VERIFY(board): with AUTO_COMP the second from hh:00:01 to hh:00:02 lasts (32768 - RTC_COMP) / 32768 s (RTC_COMP_MSB:LSB signed), every other second 1 s, and the calendar seconds start at 0 sub-seconds when STOP_RTC is set; TI: SLVSEA7B 8.3.10.5 gives the T_ADJ formula, silent on the phase of the 32 kHz divider at the start; check: on the EVM set 04:00:00, RTC_COMP 4000h, AUTO_COMP 1, start the RTC and read RTC_SECONDS every 100 ms: 01 until 1.5 s, then 02.
 * HW-VERIFY(board): ROUND_30S rounds the time it is written at (second >= 30 up, else down) and the calendar takes the rounded value at the next second boundary, the bit reading 1 until then; TI: SLVSEA7B 8.3.10.2 "TC values are set to the closest minute value at the next second", silent on which second is rounded; check: on the EVM set 10:59:29, start, write ROUND_30S at 10:59:29.1 and read 10:59:00 after 1 s (10:59:30 would round up).
 */
static int64_t tps6594_rtc_ns(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    int64_t t = qemu_clock_get_ns(rtc_clock) + s->rtc_offset;

    for (;;) {
        if (s->rtc_round_at && t >= s->rtc_round_at) {
            int64_t d = s->rtc_round_to * RTC_NS - s->rtc_round_at;

            s->rtc_offset += d;
            t += d;
            s->rtc_round_at = 0;
            r[R_RTC_CTRL_1] &= ~RTC_CTRL_1_ROUND_30S;
            tps6594_rtc_comp_rearm(s, t);
            continue;
        }
        if ((r[R_RTC_CTRL_1] & RTC_CTRL_1_AUTO_COMP) && t >= s->rtc_comp_next) {
            int64_t c = tps6594_rtc_comp_ns(s);

            if (t < s->rtc_comp_next + RTC_NS - c) {
                return MIN(t, s->rtc_comp_next + RTC_NS - 1);   /* second 1 */
            }
            s->rtc_offset += c;
            t += c;
            s->rtc_comp_next += 3600 * RTC_NS;
            continue;
        }
        return t;
    }
}

/* The rtc_clock time of the next change of the calendar's second. */
static int64_t tps6594_rtc_next_tick(TPS6594State *s)
{
    int64_t t = tps6594_rtc_ns(s);
    int64_t ev = (t / RTC_NS + 1) * RTC_NS;

    if ((s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_AUTO_COMP) &&
        t >= s->rtc_comp_next) {
        ev = s->rtc_comp_next + RTC_NS - tps6594_rtc_comp_ns(s);
    }
    return ev - s->rtc_offset;
}

/* The current calendar as register values, counting or frozen. */
static void tps6594_rtc_now(TPS6594State *s, uint8_t *t)
{
    bool h12 = s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_MODE_12_24;
    struct tm tm;
    time_t secs;

    if (!tps6594_rtc_running(s)) {
        memcpy(t, &s->regs[0][R_RTC_SECONDS], RTC_TIME_REGS);
        return;
    }
    secs = tps6594_rtc_ns(s) / RTC_NS;
    gmtime_r(&secs, &tm);
    t[0] = to_bcd(tm.tm_sec);
    t[1] = to_bcd(tm.tm_min);
    t[2] = tps6594_hours_to_reg(h12, tm.tm_hour);
    t[3] = to_bcd(tm.tm_mday);
    t[4] = to_bcd(tm.tm_mon + 1);
    t[5] = to_bcd(tm.tm_year % 100);
    t[6] = (tm.tm_wday + s->rtc_wday_offset) % 7;
}

/* ROUND_30S (8.3.10.2): the closest minute, at the next second */
static void tps6594_rtc_round(TPS6594State *s)
{
    int64_t t = tps6594_rtc_ns(s);
    int64_t secs = t / RTC_NS;

    s->rtc_round_to = secs - secs % 60 + (secs % 60 >= 30 ? 60 : 0);
    s->rtc_round_at = (secs + 1) * RTC_NS;
}

/* Counting starts (or goes on) from the calendar in t, at sub-second 0. */
static void tps6594_rtc_start_from(TPS6594State *s, const uint8_t *t)
{
    bool h12 = s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_MODE_12_24;
    struct tm tm, now;
    int wday;
    time_t secs;

    tps6594_rtc_regs_to_tm(h12, t, &tm);
    wday = tm.tm_wday;
    secs = mktimegm(&tm);
    s->rtc_offset = (int64_t)secs * RTC_NS - qemu_clock_get_ns(rtc_clock);
    gmtime_r(&secs, &now);
    s->rtc_wday_offset = (wday - now.tm_wday + 7) % 7;
    s->rtc_round_at = 0;
    tps6594_rtc_comp_rearm(s, (int64_t)secs * RTC_NS);
    if (s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_ROUND_30S) {
        tps6594_rtc_round(s);
    }
}

/* rtc-running at power-on: QEMU's RTC time (-rtc base=) */
static void tps6594_rtc_start_qemu(TPS6594State *s)
{
    struct tm tm;

    qemu_get_timedate(&tm, 0);
    s->rtc_offset = (int64_t)mktimegm(&tm) * RTC_NS -
                    qemu_clock_get_ns(rtc_clock);
    s->rtc_wday_offset = 0;
    s->rtc_round_at = 0;
    tps6594_rtc_comp_rearm(s, qemu_clock_get_ns(rtc_clock) + s->rtc_offset);
}

/* A write to RTC_SECONDS..RTC_WEEKS: sets that field of the calendar. */
static void tps6594_rtc_write_time(TPS6594State *s, uint8_t reg, uint8_t val)
{
    uint8_t t[RTC_TIME_REGS];

    if (!tps6594_rtc_running(s)) {
        s->regs[0][reg] = val;
        return;
    }
    tps6594_rtc_now(s, t);
    t[reg - R_RTC_SECONDS] = val;
    tps6594_rtc_start_from(s, t);
}

static uint8_t tps6594_rtc_read_time(TPS6594State *s, uint8_t reg)
{
    uint8_t t[RTC_TIME_REGS];

    if (s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_RTC_V_OPT) {
        return s->rtc_shadow[reg - R_RTC_SECONDS];
    }
    tps6594_rtc_now(s, t);
    return t[reg - R_RTC_SECONDS];
}

static void tps6594_rtc_write_ctrl_1(TPS6594State *s, uint8_t val)
{
    uint8_t *r = s->regs[0];
    uint8_t old = r[R_RTC_CTRL_1];
    uint8_t rise = val & ~old;
    bool was_running = old & RTC_CTRL_1_STOP_RTC;
    uint8_t t[RTC_TIME_REGS];

    tps6594_rtc_now(s, t);
    old = r[R_RTC_CTRL_1];      /* a ROUND_30S may have been applied */
    if ((old ^ val) & RTC_CTRL_1_MODE_12_24) {
        /* Data sheet: the mode switches without disturbing the RTC. */
        t[2] = tps6594_hours_to_reg(val & RTC_CTRL_1_MODE_12_24,
                   tps6594_hours_from_reg(old & RTC_CTRL_1_MODE_12_24, t[2]));
    }
    if (s->rtc_round_at) {
        val |= RTC_CTRL_1_ROUND_30S;    /* pending: clears by itself */
    }
    r[R_RTC_CTRL_1] = val;
    if (!(val & RTC_CTRL_1_STOP_RTC)) {
        /* Frozen (or just stopped): the calendar is held in the registers. */
        memcpy(&r[R_RTC_SECONDS], t, RTC_TIME_REGS);
        s->rtc_round_at = 0;
    } else if (!was_running || ((old ^ val) & RTC_CTRL_1_MODE_12_24)) {
        tps6594_rtc_start_from(s, t);
    } else if ((rise & RTC_CTRL_1_ROUND_30S) && !s->rtc_round_at) {
        tps6594_rtc_round(s);
    }
    if ((rise & RTC_CTRL_1_AUTO_COMP) && tps6594_rtc_running(s)) {
        tps6594_rtc_comp_rearm(s, tps6594_rtc_ns(s));
    }
    if (rise & RTC_CTRL_1_GET_TIME) {
        /* 0 -> 1 latches the calendar; it has to be cleared and set again. */
        tps6594_rtc_now(s, s->rtc_shadow);
    }
    if (rise & RTC_CTRL_1_SET_32_COUNTER) {
        qemu_log_mask(LOG_UNIMP, "tps6594: RTC SET_32_COUNTER: the 32 kHz "
                      "counter itself is not readable in the model\n");
    }
}

/*
 * Pins, rails and the state machine
 * ---------------------------------
 * The pin levels of GPIO1-11 (bits 0-10) and ENABLE/NPWRON (bit 11) are
 * computed from GPIOn_CONF (data sheet 8.3.7, 8.7.1.49-60), GPIO_OUT and
 * the level the board applies (GPIO in "gpio", "enable"); an undriven
 * input reads its pull (PU_PD_EN, PU_SEL), else 0. Bits 12-14 of
 * pin_level hold the nRSTOUT, nRSTOUT_SOC and power-off outputs.
 */
#define PIN_NRSTOUT     12
#define PIN_NRSTOUT_SOC 13
#define PIN_POWER_OFF   14

static void tps6594_fsm_error(TPS6594State *s, int trig);
static void tps6594_store(TPS6594State *s, uint8_t reg, uint8_t val);
static void tps6594_wd_trigger(TPS6594State *s);
static void tps6594_wd_start(TPS6594State *s);
static void tps6594_wd_stop(TPS6594State *s);
static void tps6594_fsm_eval(TPS6594State *s);
static void tps6594_enable_edge(TPS6594State *s, bool level);
static void tps6594_lp_wakeup(TPS6594State *s, int pin, bool npwron);
static bool tps6594_lp_standby(TPS6594State *s);

static uint8_t tps6594_gpio_sel(TPS6594State *s, int n)
{
    return s->regs[0][R_GPIO1_CONF + n] >> 5;
}

/* GPIOn_SEL decodes, data sheet 8.7.1.49-59 */
static bool tps6594_pin_is_nrstout_soc(TPS6594State *s, int n)
{
    uint8_t sel = tps6594_gpio_sel(s, n);

    return (n == 0 || n == 10) && (sel == 2 || sel == 3);
}

static int tps6594_pin_nerr(TPS6594State *s, int n)
{
    uint8_t sel = tps6594_gpio_sel(s, n);

    if (n == 2 && (sel == 2 || sel == 3)) {
        return 1;                       /* GPIO3 NERR_SOC */
    }
    if (n == 6 && sel >= 1 && sel <= 3) {
        return 0;                       /* GPIO7 NERR_MCU */
    }
    return -1;
}

static bool tps6594_pin_is_trig_wdog(TPS6594State *s, int n)
{
    return (n == 1 || n == 10) && tps6594_gpio_sel(s, n) == 1;
}

static bool tps6594_pin_is_disable_wdog(TPS6594State *s, int n)
{
    uint8_t sel = tps6594_gpio_sel(s, n);

    return (n == 7 && sel == 3) || (n == 8 && sel == 2);
}

static bool tps6594_pin_is_pgood(TPS6594State *s, int n)
{
    return n == 8 && tps6594_gpio_sel(s, n) == 1;
}

/*
 * 8.3.7: a GPIO interrupt applies to the primary function and to
 * nRSTOUT_SOC, PGOOD, nERR_MCU, nERR_SoC, TRIG_WDOG, DISABLE_WDOG,
 * NSLEEP1/2, WKUP1/2, LP_WKUP1/2 (SEL 4-7 on every pin), not to the I2C2,
 * SPMI and clock functions.
 */
static bool tps6594_pin_irq_capable(TPS6594State *s, int n)
{
    uint8_t sel = tps6594_gpio_sel(s, n);

    return sel == 0 || sel >= 4 || tps6594_pin_is_nrstout_soc(s, n) ||
           tps6594_pin_nerr(s, n) >= 0 || tps6594_pin_is_trig_wdog(s, n) ||
           tps6594_pin_is_disable_wdog(s, n) || tps6594_pin_is_pgood(s, n);
}

static bool tps6594_rail_fault(TPS6594State *s, int rail);

/* PGOOD (8.3.4): low while a rail selected in PGOOD_SEL_x has OV or UV */
static bool tps6594_pgood(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    bool good = true;

    for (int i = 0; i < TPS6594_RAILS; i++) {
        uint8_t sel = i < 4 ? r[0x78] >> (2 * i) : i == 4 ? r[0x79] :
                      r[0x7a] >> (2 * (i - 5));

        if ((sel & 3) && tps6594_rail_fault(s, i)) {
            good = false;
        }
    }
    if ((r[0x7b] & 1) && (s->faults & (3ULL << 36))) {
        good = false;                   /* PGOOD_SEL_VCCA */
    }
    return good ^ !!(r[0x7b] & (1 << 6));   /* PGOOD_POL */
}

static bool tps6594_pin_input(TPS6594State *s, int n)
{
    uint8_t conf = s->regs[0][R_GPIO1_CONF + n];

    if (s->pin_driven & (1 << n)) {
        return s->pin_ext & (1 << n);
    }
    if (tps6594_pin_is_disable_wdog(s, n)) {
        return s->wdog_disable_pin;     /* the board's strap */
    }
    return (conf & (1 << 3)) && (conf & (1 << 2));  /* pull-up selected */
}

static uint16_t tps6594_pin_levels(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    uint16_t v = 0;

    for (int n = 0; n < 11; n++) {
        uint8_t conf = r[R_GPIO1_CONF + n];
        bool out = (n < 8 ? r[R_GPIO_OUT_1] >> n : r[R_GPIO_OUT_2] >> (n - 8))
                   & 1;
        bool lvl;
        int x = tps6594_pin_nerr(s, n);

        if (conf >> 5 == 0 && (conf & 1)) {
            /* output; open drain: low or released to the line's level */
            lvl = out && (!(conf & 2) || !(s->pin_driven & (1 << n)) ||
                          (s->pin_ext & (1 << n)));
        } else if (tps6594_pin_is_nrstout_soc(s, n)) {
            lvl = r[R_MISC_CTRL] & MISC_NRSTOUT_SOC;
        } else if (tps6594_pin_is_pgood(s, n)) {
            lvl = tps6594_pgood(s);
        } else if (x >= 0) {
            lvl = s->esm_pin[x];
        } else {
            lvl = tps6594_pin_input(s, n);
        }
        v |= lvl << n;
    }
    if (s->pin_driven & (1 << PIN_ENABLE)) {
        v |= (s->pin_ext & (1 << PIN_ENABLE));
    } else {
        v |= 1 << PIN_ENABLE;           /* EVM: ENABLE high (on) */
    }
    v |= (r[R_MISC_CTRL] & MISC_NRSTOUT) ? 1 << PIN_NRSTOUT : 0;
    v |= (r[R_MISC_CTRL] & MISC_NRSTOUT_SOC) ? 1 << PIN_NRSTOUT_SOC : 0;
    /* the SoC unpowered (RETENTION: DDR only): at the end of the sequence */
    if (!s->seq && (s->fsm_state == TPS6594_FSM_STANDBY ||
                    s->fsm_state == TPS6594_FSM_LP_STANDBY ||
                    s->fsm_state == TPS6594_FSM_RETENTION ||
                    (s->fsm_state == TPS6594_FSM_SAFE_RECOVERY &&
                     !timer_pending(s->fsm_timer)))) {
        v |= 1 << PIN_POWER_OFF;
    }
    return v;
}

static bool tps6594_pin_is_output(TPS6594State *s, int n)
{
    uint8_t conf = s->regs[0][R_GPIO1_CONF + n];

    return (conf >> 5 == 0 && (conf & 1)) ||
           tps6594_pin_is_nrstout_soc(s, n) || tps6594_pin_is_pgood(s, n);
}

/*
 * Recompute the pins; drive the changed outputs; a changed GPIO sets its
 * rising or falling interrupt unless masked (MASK_GPIO*), and the pin's
 * function sees the edge. edges = false: only the baseline (reset).
 */
static void tps6594_update_pins_edges(TPS6594State *s, bool edges)
{
    uint8_t *r = s->regs[0];

    if (s->pins_busy) {
        return;     /* re-entered from a pin's function: the loop below */
    }
    s->pins_busy = true;
    for (int iter = 0; iter < 8; iter++) {
        uint16_t v = tps6594_pin_levels(s);
        uint16_t chg = v ^ s->pin_level;

        if (!chg) {
            break;
        }
        s->pin_level = v;
        for (int n = 0; n < 11; n++) {
            bool lvl = v & (1 << n);
            bool unmasked;

            if (!(chg & (1 << n))) {
                continue;
            }
            if (tps6594_pin_is_output(s, n)) {
                qemu_set_irq(s->gpio_out[n], lvl);
            }
            if (!edges || !tps6594_pin_irq_capable(s, n)) {
                continue;
            }
            if (n < 8) {
                uint8_t m = r[lvl ? R_MASK_GPIO1_8_RISE : R_MASK_GPIO1_8_FALL];

                unmasked = !(m & (1 << n));
            } else {
                unmasked = !(r[R_MASK_GPIO9_11] &
                             (1 << (n - 8 + (lvl ? 3 : 0))));
            }
            if (tps6594_lp_standby(s)) {
                /*
                 * LDOVINT off: only LP_WKUP1/2 (GPIO3/4 SEL 6/7, their
                 * masks in the RTC domain) wake the device (8.4.1.2.4.5).
                 */
                if ((n == 2 || n == 3) && tps6594_gpio_sel(s, n) >= 6 &&
                    unmasked) {
                    tps6594_lp_wakeup(s, n, false);
                    break;
                }
                continue;
            }
            if (unmasked) {
                if (n < 8) {
                    r[R_INT_GPIO1_8] |= 1 << n;
                } else {
                    r[R_INT_GPIO] |= 1 << (n - 8);
                }
            }
            tps6594_update_int(s);
            if (lvl && tps6594_pin_is_trig_wdog(s, n)) {
                tps6594_wd_trigger(s);
            }
            /*
             * WKUP1 / WKUP2 (SEL 6 / 7): the edge's GPIOx_INT is the wake
             * request, held until it is cleared (8.4.1.2.4.4): taken by
             * tps6594_fsm_eval() below.
             */
        }
        if (chg & (1 << PIN_NRSTOUT)) {
            qemu_set_irq(s->nrstout, !!(v & (1 << PIN_NRSTOUT)));
        }
        if (chg & (1 << PIN_NRSTOUT_SOC)) {
            qemu_set_irq(s->nrstout_soc, !!(v & (1 << PIN_NRSTOUT_SOC)));
        }
        if (chg & (1 << PIN_POWER_OFF)) {
            qemu_set_irq(s->power_off, !!(v & (1 << PIN_POWER_OFF)));
        }
        if (edges && (chg & (1 << PIN_ENABLE))) {
            tps6594_enable_edge(s, v & (1 << PIN_ENABLE));
        }
    }
    s->pins_busy = false;
    if (edges) {
        tps6594_fsm_eval(s);            /* NSLEEP pins, GPIO8/10, WKUP */
    }
}

static void tps6594_update_pins(TPS6594State *s)
{
    tps6594_update_pins_edges(s, true);
}

/* GPIO in "gpio" (11) and "enable": the level the board applies */
static void tps6594_set_pin(void *opaque, int n, int level)
{
    TPS6594State *s = opaque;

    s->pin_driven |= 1 << n;
    s->pin_ext = (s->pin_ext & ~(1 << n)) | (level ? 1 << n : 0);
    tps6594_update_pins(s);
}

static void tps6594_set_enable(void *opaque, int n, int level)
{
    tps6594_set_pin(opaque, PIN_ENABLE, level);
}

/*
 * Rails: 0-4 BUCK1-5, 5-8 LDO1-4. Group (RAIL_SEL_1-3, 8.4.1.3.1): 0 none,
 * 1 MCU, 2 SOC, 3 OTHER.
 */
static uint8_t tps6594_rail_ctrl(int rail)
{
    return rail < 5 ? R_BUCK1_CTRL + 2 * rail : R_LDO1_CTRL + rail - 5;
}

static int tps6594_rail_group(TPS6594State *s, int rail)
{
    uint8_t *r = s->regs[0];

    if (rail < 4) {
        return (r[R_RAIL_SEL_1] >> (2 * rail)) & 3;
    }
    if (rail < 8) {
        return (r[R_RAIL_SEL_1 + 1] >> (2 * (rail - 4))) & 3;
    }
    return r[R_RAIL_SEL_1 + 2] & 3;
}

static void tps6594_set_rails(TPS6594State *s, uint16_t on)
{
    for (int i = 0; i < TPS6594_RAILS; i++) {
        uint8_t *c = &s->regs[0][tps6594_rail_ctrl(i)];

        *c = (*c & ~1) | ((on >> i) & 1);
    }
}

/*
 * GPIO outs "mcu-pwr" and "soc-pwr" for board code (the sleep area): high
 * while the state has the MCU, resp. the SoC rail group on and its reset
 * released (ACTIVE, MCU ONLY and PWR_SOC_ERR with NRSTOUT for the MCU's,
 * ACTIVE with NRSTOUT_SOC for the SoC's): soc-pwr rises at 13 ms of
 * TO_ACTIVE (SLVUCI2A Figure 5-11), when the SoC leaves reset.
 */
static void tps6594_update_pwr(TPS6594State *s)
{
    int st = s->fsm_state;
    uint8_t misc = s->regs[0][R_MISC_CTRL];
    bool mcu = (st == TPS6594_FSM_ACTIVE || st == TPS6594_FSM_MCU_ONLY ||
                st == TPS6594_FSM_PWR_SOC_ERR) && (misc & MISC_NRSTOUT);
    bool soc = st == TPS6594_FSM_ACTIVE && (misc & MISC_NRSTOUT_SOC);
    uint8_t v = mcu | (soc << 1);

    if (v == s->pwr_out) {
        return;
    }
    s->pwr_out = v;
    qemu_set_irq(s->mcu_pwr, mcu);
    qemu_set_irq(s->soc_pwr, soc);
}

static const char *const tps6594_fsm_names[] = {
    "ACTIVE", "MCU_ONLY", "RETENTION", "PWR_SOC_ERR", "STANDBY",
    "LP_STANDBY", "SAFE_RECOVERY",
};

/*
 * The NVM's power sequences (SLVUCI2A 5.3, the TPS6594133A-Q1 of the J784S4
 * EVM, Figures 5-2 to 5-13), as timed register writes: at "us" after the
 * start, reg = (reg & keep) | data, if the condition on FSM_I2C_TRIGGERS
 * holds. The rails are the EN bits of BUCKn_CTRL / LDOn_CTRL (BUCK12 is
 * BUCK1, BUCK2_EN stays 0), GPIO5 EN_GPIO_RET and GPIO6 EN_DDR_RET are
 * GPIO_OUT_1 bits 4 and 5, GPIO9 EN_3V3_VIO is GPIO_OUT_2 bit 0, the resets
 * MISC_CTRL NRSTOUT / NRSTOUT_SOC. The state is the destination from the
 * start (fsm-state, tps6594_pfsm_state()); triggers are evaluated again at
 * the end; a SAFE trigger aborts a running sequence.
 */
/* HW-VERIFY(board): a PMIC-A state change (TO_ACTIVE, TO_MCU, TO_RETENTION, TO_STANDBY, PWR_SOC_ERROR, the safe sequences) switches each rail enable bit, nRSTOUT, nRSTOUT_SOC, EN_DRV and the GPIOs 5, 6 and 9 at the total delay SLVUCI2A Figures 5-2 to 5-13 give for it (TO_ACTIVE: LDO2/GPIO9 0 us, LDO1/LDO4/BUCK4 2 ms, BUCK5 3 ms, LDO3 3.5 ms, BUCK3/BUCK12 8.5 ms, resets 13 ms), as a step without ramp, and fsm-state reads the destination from the start; this replaces the earlier mark that the change took no time; TI: SLVUCI2A 5.3 gives the delays, not when the PFSM's state register changes nor the ramps; check: scope H_MCU_PORz_1V8, H_SOC_PORz_1V8 and one SoC rail on the EVM across a power-up and a suspend and resume, and compare with the figures */
enum {
    TPS6594_SEQ_NONE, TPS6594_SEQ_TO_ACTIVE, TPS6594_SEQ_TO_MCU,
    TPS6594_SEQ_TO_STANDBY, TPS6594_SEQ_TO_RETENTION,
    TPS6594_SEQ_PWR_SOC_ERR, TPS6594_SEQ_TO_SAFE_ORDERLY,
    TPS6594_SEQ_TO_SAFE_SEVERE, TPS6594_SEQ_N,
};
enum { C_ALL, C_I2C7, C_NI2C7, C_I2C5, C_NI2C5, C_END };
#define TRIG_I2C_0          (1 << 0)
#define TRIG_I2C_5          (1 << 5)
#define TRIG_I2C_7          (1 << 7)

typedef struct TPS6594SeqStep {
    uint32_t us;
    uint8_t reg, data, keep, cond;
} TPS6594SeqStep;

#define R_BUCK3_CTRL        0x08
#define R_BUCK4_CTRL        0x0a
#define R_BUCK5_CTRL        0x0c
#define R_LDO2_CTRL         0x1e
#define R_LDO3_CTRL         0x1f
#define R_LDO4_CTRL         0x20
#define SQ_ON(t, reg, c)    { t, reg, 0x01, 0xfe, c }
#define SQ_OFF(t, reg, c)   { t, reg, 0x00, 0xfe, c }
#define SQ_G5(t, v, c)      { t, R_GPIO_OUT_1, (v) ? 0x10 : 0, 0xef, c }
#define SQ_G6(t, v, c)      { t, R_GPIO_OUT_1, (v) ? 0x20 : 0, 0xdf, c }
#define SQ_G9(t, v)         { t, R_GPIO_OUT_2, (v) ? 0x01 : 0, 0xfe, C_ALL }
#define SQ_FORCE(t, v)      { t, R_ENABLE_DRV_STAT, (v) ? 0x08 : 0, 0xf7, C_ALL }
#define SQ_W(t, reg, d, k)  { t, reg, d, k, C_ALL }
#define SQ_END(t)           { t, 0, 0, 0xff, C_END }

/* 5.3.8, Figure 5-11 */
static const TPS6594SeqStep tps6594_seq_to_active[] = {
    /* clear SPMI_LPM_EN and LPM_EN, set AMUXOUT_EN and CLKMON_EN */
    SQ_W(0, R_MISC_CTRL, 0x18, 0xfb), SQ_W(0, R_ENABLE_DRV_STAT, 0, 0xef),
    SQ_G9(0, 1), SQ_ON(0, R_LDO2_CTRL, C_ALL),
    SQ_ON(2000, R_LDO4_CTRL, C_ALL), SQ_ON(2000, R_LDO1_CTRL, C_ALL),
    SQ_ON(2000, R_BUCK4_CTRL, C_ALL),
    SQ_ON(3000, R_BUCK5_CTRL, C_ALL),
    SQ_ON(3500, R_LDO3_CTRL, C_ALL),
    SQ_ON(8500, R_BUCK3_CTRL, C_ALL), SQ_ON(8500, R_BUCK1_CTRL, C_ALL),
    /* nRSTOUT, nRSTOUT_SOC; "At the end ... FORCE_EN_DRV_LOW is cleared" */
    SQ_W(13000, R_MISC_CTRL, 0x03, 0xfc), SQ_FORCE(13000, 0),
    SQ_END(13000),
};

/* 5.3.7, Figures 5-9 (I2C_7 high) and 5-10 (I2C_7 low) */
static const TPS6594SeqStep tps6594_seq_to_mcu[] = {
    /* set AMUXOUT_EN, CLKMON_EN; clear LPM_EN, NRSTOUT_SOC, SPMI_LPM_EN */
    SQ_W(0, R_MISC_CTRL, 0x18, 0xe1), SQ_W(0, R_ENABLE_DRV_STAT, 0, 0xef),
    SQ_OFF(500, R_BUCK1_CTRL, C_NI2C7), SQ_G6(500, 0, C_NI2C7),
    SQ_OFF(500, R_BUCK3_CTRL, C_ALL),
    SQ_OFF(1000, R_LDO3_CTRL, C_ALL),
    SQ_OFF(3000, R_BUCK4_CTRL, C_ALL),
    SQ_G9(3500, 0), SQ_ON(3500, R_LDO2_CTRL, C_ALL),
    SQ_ON(5500, R_LDO4_CTRL, C_ALL), SQ_ON(5500, R_LDO1_CTRL, C_ALL),
    SQ_G6(5500, 1, C_I2C7),
    SQ_ON(6500, R_BUCK5_CTRL, C_ALL),
    SQ_ON(12000, R_BUCK1_CTRL, C_I2C7),
    SQ_FORCE(16500, 0), SQ_W(16500, R_MISC_CTRL, 0x01, 0xfe),
    SQ_END(16500),
};

/*
 * 5.3.2, Figure 5-3 (TO_STANDBY and TO_SAFE_ORDERLY): resets and the
 * retention GPIOs first (SLVSEA7B 8.3.8: the PFSM clears NRSTOUT and
 * NRSTOUT_SOC before the rails ramp down), EN_DRV forced low (5.1), at
 * the end "Set LPM_EN" ADDR=0x81 DATA=0x04 MASK=0xEB.
 */
#define TPS6594_SEQ_DOWN(c5, c6) \
    SQ_W(0, R_MISC_CTRL, 0x00, 0xfc), SQ_FORCE(0, 1), \
    SQ_W(0, R_ENABLE_DRV_REG, 0x00, 0xfe), \
    SQ_G5(0, 0, c5), SQ_G6(0, 0, c6), \
    SQ_OFF(500, R_BUCK1_CTRL, c6), SQ_OFF(500, R_BUCK3_CTRL, C_ALL), \
    SQ_OFF(1000, R_LDO3_CTRL, C_ALL), \
    SQ_OFF(2000, R_BUCK5_CTRL, C_ALL), \
    SQ_OFF(3000, R_BUCK4_CTRL, C_ALL), SQ_OFF(3000, R_LDO1_CTRL, C_ALL), \
    SQ_OFF(3000, R_LDO4_CTRL, C_ALL), \
    SQ_G9(3500, 0), SQ_OFF(3500, R_LDO2_CTRL, C_ALL), \
    SQ_W(3500, R_MISC_CTRL, 0x04, 0xeb)

static const TPS6594SeqStep tps6594_seq_to_standby[] = {
    TPS6594_SEQ_DOWN(C_ALL, C_ALL),
    SQ_END(3500),
};

/* the same, then 16 ms before SAFE_RECOVERY's recovery (5.3.2) */
static const TPS6594SeqStep tps6594_seq_to_safe_orderly[] = {
    TPS6594_SEQ_DOWN(C_ALL, C_ALL),
    SQ_END(19500),
};

/*
 * 5.3.9, Figures 5-12 and 5-13: GPIO5 high if I2C_5, GPIO6 high and
 * BUCK12 kept if I2C_7; the rest as TO_STANDBY ("At the end of the
 * sequence, the PMIC set the LPM_EN and clear the AMUXOUT_EN").
 */
/* HW-VERIFY(pmic): TO_RETENTION ends 16 ms after its last rail step (3500 us), as TO_SAFE_ORDERLY does, before the PMIC takes the next trigger; TI: SLVUCI2A 5.3.9 Figures 5-12/5-13 give the rail delays only; check: on the EVM write NSLEEP 00 (0x48:0x86) then at once 03 and scope H_MCU_PORz_1V8: the rails come back about 19.5 ms after the first write if the model is right */
static const TPS6594SeqStep tps6594_seq_to_retention[] = {
    SQ_W(0, R_MISC_CTRL, 0x00, 0xfc), SQ_W(0, R_ENABLE_DRV_REG, 0x00, 0xfe),
    SQ_G5(0, 0, C_NI2C5), SQ_G5(0, 1, C_I2C5),
    SQ_G6(0, 0, C_NI2C7), SQ_G6(0, 1, C_I2C7),
    SQ_OFF(500, R_BUCK1_CTRL, C_NI2C7), SQ_OFF(500, R_BUCK3_CTRL, C_ALL),
    SQ_OFF(1000, R_LDO3_CTRL, C_ALL),
    SQ_OFF(2000, R_BUCK5_CTRL, C_ALL),
    SQ_OFF(3000, R_BUCK4_CTRL, C_ALL), SQ_OFF(3000, R_LDO1_CTRL, C_ALL),
    SQ_OFF(3000, R_LDO4_CTRL, C_ALL),
    SQ_G9(3500, 0), SQ_OFF(3500, R_LDO2_CTRL, C_ALL),
    SQ_W(3500, R_MISC_CTRL, 0x04, 0xeb),
    SQ_END(19500),
};

/* 5.3.5, Figures 5-6 (I2C_7 high) and 5-7 (I2C_7 low) */
/* HW-VERIFY(pmic): in PWR_SOC_ERROR GPIO6 (EN_DDR_RET) is set high at 500 us when I2C_7 is 1 and cleared when it is 0, BUCK12 kept with I2C_7; TI: SLVUCI2A 5.3.5 says the DDR supplies and control signals "remain energized (I2C_7=1) or disabled (I2C_7=0)" and Figure 5-6 lists GPIO6 at 500 us without its direction in the text held; check: on the EVM with 0x48:0x85 bit 7 set and GPIO8_FSM_MASK cleared (0x48:0x47 bit 6), pull MAIN_PWRGRP_IRQn (GPIO8) low and read 0x48:0x3D bit 5 */
static const TPS6594SeqStep tps6594_seq_pwr_soc_err[] = {
    SQ_W(0, R_MISC_CTRL, 0x18, 0xe1), SQ_W(0, R_ENABLE_DRV_STAT, 0, 0xef),
    SQ_OFF(500, R_BUCK3_CTRL, C_ALL), SQ_OFF(500, R_BUCK1_CTRL, C_NI2C7),
    SQ_G6(500, 0, C_NI2C7), SQ_G6(500, 1, C_I2C7),
    SQ_OFF(1000, R_LDO3_CTRL, C_ALL),
    SQ_OFF(3000, R_BUCK4_CTRL, C_ALL),
    SQ_G9(3500, 0),
    SQ_END(3500),
};

/* 5.3.1, Figure 5-2: everything at 0 us; then 16 ms and 500 ms */
static const TPS6594SeqStep tps6594_seq_to_safe_severe[] = {
    SQ_W(0, R_MISC_CTRL, 0x04, 0xe8), SQ_FORCE(0, 1),
    SQ_W(0, R_ENABLE_DRV_REG, 0x00, 0xfe),
    SQ_W(0, R_GPIO_OUT_1, 0x00, 0xcf), SQ_G9(0, 0),
    SQ_OFF(0, R_BUCK1_CTRL, C_ALL), SQ_OFF(0, R_BUCK3_CTRL, C_ALL),
    SQ_OFF(0, R_BUCK4_CTRL, C_ALL), SQ_OFF(0, R_BUCK5_CTRL, C_ALL),
    SQ_OFF(0, R_LDO1_CTRL, C_ALL), SQ_OFF(0, R_LDO2_CTRL, C_ALL),
    SQ_OFF(0, R_LDO3_CTRL, C_ALL), SQ_OFF(0, R_LDO4_CTRL, C_ALL),
    SQ_END(516000),
};

static const struct {
    const char *name;
    const TPS6594SeqStep *steps;
    int n;
} tps6594_seqs[TPS6594_SEQ_N] = {
#define SEQ(id, name, t) [id] = { name, t, ARRAY_SIZE(t) }
    SEQ(TPS6594_SEQ_TO_ACTIVE, "TO_ACTIVE", tps6594_seq_to_active),
    SEQ(TPS6594_SEQ_TO_MCU, "TO_MCU", tps6594_seq_to_mcu),
    SEQ(TPS6594_SEQ_TO_STANDBY, "TO_STANDBY", tps6594_seq_to_standby),
    SEQ(TPS6594_SEQ_TO_RETENTION, "TO_RETENTION", tps6594_seq_to_retention),
    SEQ(TPS6594_SEQ_PWR_SOC_ERR, "PWR_SOC_ERROR", tps6594_seq_pwr_soc_err),
    SEQ(TPS6594_SEQ_TO_SAFE_ORDERLY, "TO_SAFE_ORDERLY",
        tps6594_seq_to_safe_orderly),
    SEQ(TPS6594_SEQ_TO_SAFE_SEVERE, "TO_SAFE_SEVERE",
        tps6594_seq_to_safe_severe),
#undef SEQ
};

static void tps6594_fsm_timer(void *opaque);

static bool tps6594_seq_cond(TPS6594State *s, uint8_t cond)
{
    uint8_t trig = s->regs[0][R_FSM_I2C_TRIGGERS];

    switch (cond) {
    case C_I2C7:
        return trig & TRIG_I2C_7;
    case C_NI2C7:
        return !(trig & TRIG_I2C_7);
    case C_I2C5:
        return trig & TRIG_I2C_5;
    case C_NI2C5:
        return !(trig & TRIG_I2C_5);
    case C_END:
        return false;
    default:
        return true;
    }
}

/* The sequence's end: SAFE's recovery, power-off, the next trigger. */
static void tps6594_seq_end(TPS6594State *s)
{
    int seq = s->seq;

    s->seq = TPS6594_SEQ_NONE;
    timer_del(s->seq_timer);
    if ((seq == TPS6594_SEQ_TO_SAFE_ORDERLY ||
         seq == TPS6594_SEQ_TO_SAFE_SEVERE) &&
        s->fsm_state == TPS6594_FSM_SAFE_RECOVERY && !s->safe_stuck) {
        tps6594_fsm_timer(s);           /* recovery, or wait for the cause */
    }
    tps6594_update_pins(s);
    tps6594_update_pwr(s);
    tps6594_fsm_eval(s);
}

/* Apply the steps that are due; the watchdog follows nRSTOUT (8.3.11.2). */
static void tps6594_seq_run(TPS6594State *s)
{
    const TPS6594SeqStep *steps = tps6594_seqs[s->seq].steps;
    int n = tps6594_seqs[s->seq].n;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t *r = s->regs[0];
    uint8_t misc = r[R_MISC_CTRL];

    while (s->seq_step < n &&
           s->seq_t0 + steps[s->seq_step].us * SCALE_US <= now) {
        const TPS6594SeqStep *st = &steps[s->seq_step++];

        trace_tps6594_seq(tps6594_seqs[s->seq].name, st->us);
        if (tps6594_seq_cond(s, st->cond)) {
            r[st->reg] = (r[st->reg] & st->keep) | st->data;
            if (st->reg == R_ENABLE_DRV_STAT &&
                (r[st->reg] & ENABLE_DRV_STAT_FORCE_LOW)) {
                r[R_ENABLE_DRV_REG] &= ~1;  /* forced low (8.7.1.123) */
            }
        }
    }
    if ((misc ^ r[R_MISC_CTRL]) & MISC_NRSTOUT) {
        if (r[R_MISC_CTRL] & MISC_NRSTOUT) {
            tps6594_wd_start(s);
        } else {
            tps6594_wd_stop(s);
        }
    }
    if (s->seq_step >= n) {
        tps6594_seq_end(s);
        return;
    }
    tps6594_update_pins(s);
    tps6594_update_pwr(s);
    timer_mod(s->seq_timer, s->seq_t0 + steps[s->seq_step].us * SCALE_US);
}

/*
 * Board hook: the running sequence's remaining steps at once. For a machine
 * suspended by its firmware's suspend (j784s4-evm.c), which has no virtual
 * time while the PMIC, on its own supply, would end the sequence within
 * 20 ms.
 */
void tps6594_seq_flush(TPS6594State *s)
{
    /*
     * The sequence's end may start the next one (a trigger taken at the
     * END, Table 5-1): that runs at once too, up to the state the
     * triggers settle in (bounded: SAFE's recovery can loop).
     */
    for (int i = 0; s->seq && i < 8; i++) {
        s->seq_t0 = INT64_MIN / 2;
        tps6594_seq_run(s);
    }
}

static void tps6594_seq_timer(void *opaque)
{
    TPS6594State *s = opaque;

    if (s->seq) {
        tps6594_seq_run(s);
    }
}

/* Start sequence seq towards state dest (a running one is abandoned). */
static void tps6594_seq_start(TPS6594State *s, int seq, int dest)
{
    trace_tps6594_fsm(tps6594_fsm_names[s->fsm_state],
                      tps6594_fsm_names[dest]);
    if (dest == TPS6594_FSM_RETENTION &&
        !(s->regs[0][R_FSM_I2C_TRIGGERS] & TRIG_I2C_7)) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: suspend-to-RAM without "
                      "TRIGGER_I2C_7 (DDR retention): DDR loses power\n");
    }
    s->fsm_state = dest;
    s->seq = seq;
    s->seq_step = 0;
    s->seq_t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    tps6594_seq_run(s);
}

/* A mission-state transition with its sequence (Table 5-1's last column). */
static void tps6594_goto(TPS6594State *s, int dest)
{
    static const uint8_t seq[] = {
        [TPS6594_FSM_ACTIVE] = TPS6594_SEQ_TO_ACTIVE,
        [TPS6594_FSM_MCU_ONLY] = TPS6594_SEQ_TO_MCU,
        [TPS6594_FSM_RETENTION] = TPS6594_SEQ_TO_RETENTION,
        [TPS6594_FSM_PWR_SOC_ERR] = TPS6594_SEQ_PWR_SOC_ERR,
        [TPS6594_FSM_STANDBY] = TPS6594_SEQ_TO_STANDBY,
        [TPS6594_FSM_LP_STANDBY] = TPS6594_SEQ_TO_STANDBY,
    };

    if (s->fsm_state != dest) {
        tps6594_seq_start(s, seq[dest], dest);
    }
}

/* STARTUP_DEST (RTC_CTRL_2 6:5): 2 MCU ONLY, 3 ACTIVE (8.4.1.2.4.1) */
static int tps6594_startup_dest(TPS6594State *s)
{
    return ((s->regs[0][R_RTC_CTRL_2] >> 5) & 3) == 2 ?
           TPS6594_FSM_MCU_ONLY : TPS6594_FSM_ACTIVE;
}

/*
 * ENABLE/NPWRON pin (8.4.1.2.4.1-2, NPWRON_CONF): NPWRON_SEL 0 ENABLE, level
 * sensitive, active as ENABLE_POL says; 1 nPWRON, a push button (low =
 * pressed).
 */
#define R_STAT_STARTUP      0x73
#define STAT_ENABLE         (1 << 1)
#define R_MASK_STARTUP      0x52
#define R_MASK_MODERATE_ERR 0x54
#define INT_STARTUP_NPWRON_START (1 << 0)
#define INT_STARTUP_ENABLE  (1 << 1)
#define INT_MISC_BIST_PASS  (1 << 0)
#define INT_MODERATE_NPWRON_LONG (1 << 5)
#define NPWRON_DEBOUNCE_NS  (50 * SCALE_MS)
#define NPWRON_LONG_NS      (8000 * (int64_t)SCALE_MS)

static int tps6594_npwron_sel(TPS6594State *s)
{
    return s->regs[0][R_NPWRON_CONF] >> 6;
}

static bool tps6594_enable_level(TPS6594State *s)
{
    if (s->pin_driven & (1 << PIN_ENABLE)) {
        return s->pin_ext & (1 << PIN_ENABLE);
    }
    return true;                        /* EVM: ENABLE high (on) */
}

static bool tps6594_enable_active(TPS6594State *s)
{
    return tps6594_enable_level(s) ^
           !!(s->regs[0][R_NPWRON_CONF] & (1 << 5));    /* ENABLE_POL */
}

static bool tps6594_lp_standby(TPS6594State *s)
{
    return s->fsm_state == TPS6594_FSM_LP_STANDBY && !s->seq;
}

static void tps6594_load_defaults(TPS6594State *s, bool power_on);

/*
 * INIT (8.4.1.1) after the register load, before the sequence to the
 * mission state: WD_PWRHOLD latched from the DISABLE_WDOG pin while GPIO9
 * is still that input, then GPIO9 the output EN_3V3_VIO (SLVUCI2A Table
 * 7-1: "GPIO9 starts as an input to set WD_PWRHOLD bit, then changes to an
 * output"); the start-up interrupts of SLVUCI2A 6.1 ("Upon a successful
 * power up, the BIST_PASS_INT and ENABLE_INT interrupts are set"): nINT
 * is low until software clears them, and ENABLE_INT, an ON request, keeps
 * the device in ACTIVE until then (6.2).
 */
/* HW-VERIFY(pmic): after INIT GPIO9_CONF reads 01h (GPIO9, push-pull output) and GPIO_OUT_2 bit 0 follows EN_3V3_VIO (1 in ACTIVE, 0 in MCU ONLY and STANDBY); TI: SLVUCI2A Table 7-1 says only that GPIO9 "changes to an output", Table 4-6 gives the NVM value 48h (DISABLE_WDOG input), which register value the PFSM writes is not stated; check: on the EVM in ACTIVE i2c md 0x48 0x39 1 and i2c md 0x48 0x3e 1 */
/* HW-VERIFY(pmic): BIST_PASS_INT (INT_MISC bit 0) and ENABLE_INT (INT_STARTUP bit 1, unless ENABLE_MASK) are set after every INIT (power-up, the wake from LP_STANDBY, the recovery from SAFE_RECOVERY), so nINT is low when software starts; TI: SLVUCI2A 6.1 says so for the power-up, 6.4 that "when the PMICs return from LP_STANDBY the PFSM triggers are gated by the ENABLE_INT", silent on the recovery; check: on the EVM in U-Boot i2c md 0x48 0x65 1 and i2c md 0x48 0x66 1 before Linux runs (02h and 01h expected) */
static void tps6594_init_regs(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    bool en = tps6594_npwron_sel(s) == 0 && tps6594_enable_active(s);

    for (int n = 0; n < 11; n++) {
        if (tps6594_pin_is_disable_wdog(s, n) && tps6594_pin_input(s, n)) {
            s->regs[4][R_WD_MODE_REG] |= WD_PWRHOLD;
        }
    }
    r[R_GPIO1_CONF + 8] = 0x01;
    r[R_STAT_STARTUP] = (r[R_STAT_STARTUP] & ~STAT_ENABLE) |
                        (en ? STAT_ENABLE : 0);
    /* latched unless masked; nINT follows at the caller's update */
    r[R_INT_MISC] |= INT_MISC_BIST_PASS & ~tps6594_int_mask(s, R_INT_MISC);
    if (en) {
        r[R_INT_STARTUP] |= INT_STARTUP_ENABLE &
                            ~tps6594_int_mask(s, R_INT_STARTUP);
    }
    s->npwron_off = false;
    /* SEL_EXT_CLK reloaded 0: no external clock expected */
    s->faults &= ~(1ULL << TPS6594_FAULT_EXT_CLK);
}

/* The outputs as STANDBY leaves them, before INIT's wake sequence. */
static void tps6594_regs_off(TPS6594State *s)
{
    uint8_t *r = s->regs[0];

    tps6594_set_rails(s, 0);
    r[R_MISC_CTRL] = (r[R_MISC_CTRL] & ~0x17) | MISC_LPM_EN;
    r[R_ENABLE_DRV_STAT] |= ENABLE_DRV_STAT_FORCE_LOW;
    r[R_ENABLE_DRV_REG] &= ~1;
    r[R_GPIO_OUT_1] &= ~0x30;
    r[R_GPIO_OUT_2] &= ~0x01;
}

/*
 * The wake from LP_STANDBY (8.4.1.1 INIT: "If the device was previously in
 * LP_STANDBY state, it has received an external wake-up signal at the
 * LP_WKUP1/2 pins, the RTC alarm or timer wake-up signal, or an On Request
 * from the nPWRON/ENABLE pin"): LDOVINT on, its registers loaded from the
 * NVM (8.4.1.7; the RTC domain kept), the start-up interrupts, the waking
 * pin's GPIOx_INT (pin 0-10, else -1) or NPWRON_START_INT, then the
 * triggers decide (STANDBY's rules: an ENABLE_INT, being an ON request,
 * beats an LP_WKUP2 wake to MCU ONLY).
 */
/* HW-VERIFY(pmic): after a wake from LP_STANDBY the waking LP_WKUPx pin's GPIOx_INT bit reads 1 (set again after the LDOVINT registers were reloaded) and an unmasked ENABLE_INT takes the device to STARTUP_DEST even when the wake was an LP_WKUP2 edge; TI: SLVSEA7B 8.4.1.2.4.5 note says ENABLE_MASK must be 1 for LP_WKUP2 to wake to MCU ONLY, silent on the interrupt bit; check: on the EVM set GPIO3_CONF E0h, unmask its falling edge, enter LP_STANDBY by I2C_0 (RTC_CTRL_2 bit 3, CONFIG_1 C0h), pull GPIO3 low, then i2c md 0x48 0x64 1 (04h expected) and read 0x48:0x82 */
static void tps6594_lp_wakeup(TPS6594State *s, int pin, bool npwron)
{
    trace_tps6594_fsm("LP_STANDBY", "INIT");
    tps6594_load_defaults(s, false);
    tps6594_regs_off(s);
    tps6594_init_regs(s);
    if (pin >= 0 && pin < 8) {
        s->regs[0][R_INT_GPIO1_8] |= 1 << pin;
    }
    if (npwron) {
        tps6594_raise(s, R_INT_STARTUP, INT_STARTUP_NPWRON_START);
    }
    tps6594_update_int(s);
    s->fsm_state = TPS6594_FSM_STANDBY;
    tps6594_fsm_eval(s);
}

/* ENABLE: its active level changed (pin, ENABLE_POL) */
static void tps6594_enable_update(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    bool active = tps6594_enable_active(s);

    if (tps6594_npwron_sel(s) != 0 ||
        active == !!(r[R_STAT_STARTUP] & STAT_ENABLE)) {
        return;
    }
    r[R_STAT_STARTUP] ^= STAT_ENABLE;
    if (active && !(r[R_MASK_STARTUP] & INT_STARTUP_ENABLE)) {
        if (tps6594_lp_standby(s)) {
            tps6594_lp_wakeup(s, -1, false);    /* INIT sets ENABLE_INT */
            return;
        }
        tps6594_raise(s, R_INT_STARTUP, INT_STARTUP_ENABLE);
    }
    tps6594_fsm_eval(s);
}

/*
 * nPWRON push button (NPWRON_SEL 1; 8.4.1.2.4.1-2, Tables 8-17, 8-19): a
 * falling edge held 50 ms is a short press, latched as an ON request with
 * NPWRON_START_INT until that interrupt is cleared or a long press is
 * detected; held 8 s (tLPK_TIME) in a mission state it is the long press,
 * an OFF request with NPWRON_LONG_INT, latched until that interrupt is
 * cleared or the next short press. NPWRON_START_MASK: "the device does no
 * longer react to the changing state of the pin".
 */
/* HW-VERIFY(pmic): with NPWRON_START_MASK set neither a short press (ON request) nor a long press (OFF request) is taken, and the long-press OFF request stays latched until NPWRON_LONG_INT is cleared or the next short press; TI: SLVSEA7B 8.4.1.2.4.1 says the device "does no longer react to the changing state of the pin" with the mask set and latches the short press until NPWRON_START_INT is cleared or a long press, silent on how long the long press is held; check: on a board with NPWRON_SEL 1 (0x48:0x3C 40h) hold nPWRON 9 s: STANDBY; clear 0x48:0x67 bit 5 without pressing: the device stays in STANDBY if it was the long press alone */
static void tps6594_npwron_edge(TPS6594State *s, bool level)
{
    if (level) {
        timer_del(s->npwron_timer);     /* released */
        return;
    }
    if (s->regs[0][R_MASK_STARTUP] & INT_STARTUP_NPWRON_START) {
        return;
    }
    s->npwron_t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    timer_mod(s->npwron_timer, s->npwron_t0 + NPWRON_DEBOUNCE_NS);
}

static void tps6594_npwron_timer(void *opaque)
{
    TPS6594State *s = opaque;
    int st = s->fsm_state;

    if (tps6594_npwron_sel(s) != 1 || tps6594_enable_level(s)) {
        return;
    }
    if (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->npwron_t0 <
        NPWRON_LONG_NS) {
        s->npwron_off = false;
        s->npwron_on = true;
        timer_mod(s->npwron_timer, s->npwron_t0 + NPWRON_LONG_NS);
        if (tps6594_lp_standby(s)) {
            tps6594_lp_wakeup(s, -1, true);
            return;
        }
        tps6594_raise(s, R_INT_STARTUP, INT_STARTUP_NPWRON_START);
        tps6594_fsm_eval(s);
        return;
    }
    if (st != TPS6594_FSM_STANDBY && st != TPS6594_FSM_LP_STANDBY &&
        st != TPS6594_FSM_SAFE_RECOVERY) {
        s->npwron_on = false;
        s->npwron_off = true;
        tps6594_raise(s, R_INT_MODERATE_ERR, INT_MODERATE_NPWRON_LONG);
        tps6594_fsm_eval(s);
    }
}

/* ENABLE/NPWRON pin level changed */
static void tps6594_enable_edge(TPS6594State *s, bool level)
{
    if (tps6594_npwron_sel(s) == 0) {
        tps6594_enable_update(s);
    } else if (tps6594_npwron_sel(s) == 1) {
        tps6594_npwron_edge(s, level);
    }
}

/* NSLEEPx = NSLEEPxB or a GPIO pin with that function high (5.2 note 5) */
static uint8_t tps6594_nsleep_now(TPS6594State *s)
{
    uint8_t v = s->regs[0][R_FSM_NSLEEP_TRIGGERS] & 3;

    for (int n = 0; n < 11; n++) {
        uint8_t sel = tps6594_gpio_sel(s, n);

        if ((sel == 4 || sel == 5) && (s->pin_level & (1 << n))) {
            v |= 1 << (sel - 4);
        }
    }
    return v;
}

/* A WKUP1 (sel 6) / WKUP2 (sel 7) wake request: its GPIOx_INT is set */
static bool tps6594_wkup_pending(TPS6594State *s, uint8_t sel)
{
    uint8_t *r = s->regs[0];

    for (int n = 0; n < 11; n++) {
        bool irq = n < 8 ? r[R_INT_GPIO1_8] & (1 << n) :
                           r[R_INT_GPIO] & (1 << (n - 8));

        if (irq && tps6594_gpio_sel(s, n) == sel) {
            return true;
        }
    }
    return false;
}

/*
 * The GPIO8 / GPIO10 low triggers (SLVUCI2A 2.2, Table 5-1 2 and 12):
 * with GPIOn_FSM_MASK 0 (FSM_TRIG_MASK_2 bit 6, FSM_TRIG_MASK_3 bit 2) the
 * pin low.
 */
/* HW-VERIFY(pmic): the GPIO8 and GPIO10 low triggers act only with GPIOn_FSM_MASK = 0, on the pin's input level; a masked trigger is off whatever GPIOn_FSM_MASK_POL says (the NVM has GPIO8 masked with POL 0, which read as "masking sets the signal to 0" would be a SoC power error at every power-up); TI: SLVSEA7B 8.7.1 FSM_TRIG_MASK_2/3 define MASK and MASK_POL ("masking sets signal value to '0'/'1'"), SLVUCI2A Table 4-8 the NVM values, neither how the PFSM's "GPIO8 Low" reads a masked pin; check: on the EVM read 0x48:0x47 (55h) in ACTIVE and pull MAIN_PWRGRP_IRQn (GPIO8) low: no state change while bit 6 is set */
static bool tps6594_gpio_low_trig(TPS6594State *s, int n)
{
    uint8_t m = n == 7 ? s->regs[0][R_FSM_TRIG_MASK_2] & 0x40 :
                         s->regs[0][R_FSM_TRIG_MASK_3] & 0x04;

    return !m && !(s->pin_level & (1 << n));
}

static void tps6594_safe(TPS6594State *s, bool severe);

/*
 * The triggers by level, highest priority first (SLVUCI2A Table 5-1:
 * "Active triggers of higher priority block triggers of lower priority and
 * the associated sequence"); the immediate shutdowns, MCU power error,
 * warm resets and SoC power error are events (tps6594_fsm_error, ESM,
 * watchdog). Not taken while a sequence runs (but GPIO10, an immediate
 * trigger); evaluated again at its end.
 *  2 GPIO10 low: TO_SAFE_ORDERLY, held while low.
 *  5 OFF request: ENABLE inactive (ENABLE_MASK 0) or the nPWRON long
 *    press: TO_STANDBY (LP_STANDBY with LP_STANDBY_SEL).
 * 12 GPIO8 low in ACTIVE: PWR_SOC_ERROR. PWR_SOC_ERR takes only trigger B
 *    (NSLEEP1 low, NSLEEP2 high: MCU ONLY without a sequence, 5.1).
 * 15 ON request: ENABLE_INT, the nPWRON short press, RTC_STATUS ALARM or
 *    TIMER (Table 8-17; the FSD and the recovery are taken where they
 *    happen): STANDBY to STARTUP_DEST, MCU ONLY and RETENTION to ACTIVE.
 * 16 WKUP1 request (a SEL 6 pin's GPIOx_INT set, 8.4.1.2.4.4: "remains
 *    active until the GPIOx_INT bit is cleared"): ACTIVE.
 * 17 NSLEEP1 and NSLEEP2 high: ACTIVE (from STANDBY too).
 * 19 WKUP2 request (SEL 7): MCU ONLY.
 * 20 NSLEEP1 low, NSLEEP2 high: MCU ONLY (from ACTIVE, RETENTION).
 * 21, 22 NSLEEP2 low: RETENTION (from ACTIVE, MCU ONLY).
 * 23 TRIGGER_I2C_0, only with both NSLEEPn_MASK set (note 8): TO_STANDBY.
 * NSLEEPn_MASK set: that signal reads 1 (Table 8-20 "don't care"); both
 * set: no NSLEEP trigger.
 */
static void tps6594_fsm_eval_once(TPS6594State *s)
{
    uint8_t *r = s->regs[0];
    int st = s->fsm_state;
    uint8_t masks = r[R_CONFIG_1] >> 6;
    uint8_t ns = tps6594_nsleep_now(s) | masks;
    bool i2c0;
    int off = (r[R_RTC_CTRL_2] & RTC_CTRL_2_LP_STANDBY_SEL) ?
              TPS6594_FSM_LP_STANDBY : TPS6594_FSM_STANDBY;

    if (st == TPS6594_FSM_SAFE_RECOVERY) {
        s->i2c0_req = false;
        return;
    }
    if (st != TPS6594_FSM_LP_STANDBY && tps6594_gpio_low_trig(s, 9)) {
        tps6594_safe(s, false);
        return;
    }
    if (s->seq || st == TPS6594_FSM_LP_STANDBY) {
        return;     /* LP_STANDBY: woken by tps6594_lp_wakeup() alone */
    }
    i2c0 = s->i2c0_req;
    s->i2c0_req = false;
    s->nsleep = ns & 3;

    if (tps6594_npwron_sel(s) == 0 ?
        !(r[R_MASK_STARTUP] & INT_STARTUP_ENABLE) &&
        !tps6594_enable_active(s) : s->npwron_off) {
        if (st != TPS6594_FSM_STANDBY) {
            tps6594_goto(s, off);
        }
        goto blocked;
    }
    if (st == TPS6594_FSM_ACTIVE && tps6594_gpio_low_trig(s, 7)) {
        tps6594_goto(s, TPS6594_FSM_PWR_SOC_ERR);
        goto blocked;
    }
    if (st == TPS6594_FSM_PWR_SOC_ERR) {
        if (masks != 3 && ns == 2) {
            trace_tps6594_fsm("PWR_SOC_ERR", "MCU_ONLY");
            s->fsm_state = TPS6594_FSM_MCU_ONLY;        /* trigger B */
            tps6594_update_pwr(s);
        }
        goto blocked;
    }
    if ((r[R_INT_STARTUP] & INT_STARTUP_ENABLE) || s->npwron_on ||
        (r[R_RTC_STATUS] & (RTC_STATUS_ALARM | RTC_STATUS_TIMER))) {
        tps6594_goto(s, st == TPS6594_FSM_STANDBY ? tps6594_startup_dest(s)
                                                  : TPS6594_FSM_ACTIVE);
        goto blocked;
    }
    if (tps6594_wkup_pending(s, 6)) {
        tps6594_goto(s, TPS6594_FSM_ACTIVE);
        goto blocked;
    }
    if (masks != 3 && ns == 3) {
        tps6594_goto(s, TPS6594_FSM_ACTIVE);
        goto blocked;
    }
    if (tps6594_wkup_pending(s, 7)) {
        tps6594_goto(s, TPS6594_FSM_MCU_ONLY);
        goto blocked;
    }
    if (masks != 3) {
        if (ns == 2) {
            if (st == TPS6594_FSM_ACTIVE || st == TPS6594_FSM_RETENTION) {
                tps6594_goto(s, TPS6594_FSM_MCU_ONLY);
            }
        } else if (st == TPS6594_FSM_ACTIVE || st == TPS6594_FSM_MCU_ONLY) {
            tps6594_goto(s, TPS6594_FSM_RETENTION);
        }
        goto blocked;
    }
    if (i2c0) {
        tps6594_goto(s, off);
    }
    return;

blocked:
    if (i2c0) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: TRIGGER_I2C_0 not taken: a "
                      "higher priority trigger is active (SLVUCI2A Table 5-1; "
                      "note 8: both NSLEEPn_MASK must be set)\n");
    }
}

/* Re-entered from a transition it starts: run again from the outer call. */
static void tps6594_fsm_eval(TPS6594State *s)
{
    if (!s->powered) {
        return;     /* board wiring before the power-on reset */
    }
    if (s->eval_busy) {
        s->eval_again = true;
        return;
    }
    s->eval_busy = true;
    for (int i = 0; i < 8; i++) {
        s->eval_again = false;
        tps6594_fsm_eval_once(s);
        if (!s->eval_again) {
            break;
        }
    }
    s->eval_busy = false;
}

/*
 * Warm resets (SLVUCI2A 5.3.3 ACTIVE_TO_WARM, 5.3.6 MCU_TO_WARM, 5.3.4
 * ESM_SOC_ERROR): the reset pins low for low_ns, then high again. With
 * recov (ACTIVE_TO_WARM, MCU_TO_WARM: a watchdog or ESM_MCU error)
 * FORCE_EN_DRV_LOW is set, RECOV_CNT increments and the BUCK and LDO
 * output voltages return to their defaults; GPIOs are kept (Figure 5-4).
 */
static void tps6594_restore_vout(TPS6594State *s);

/*
 * FORCE_EN_DRV_LOW (8.7.1.123): set by the PFSM only (read-only for I2C);
 * "1h = ENABLE_DRV bit is forced low and cannot be written high".
 */
static void tps6594_force_en_drv_low(TPS6594State *s)
{
    s->regs[0][R_ENABLE_DRV_STAT] |= ENABLE_DRV_STAT_FORCE_LOW;
    s->regs[0][R_ENABLE_DRV_REG] &= ~1;
}

/*
 * May the MCU set ENABLE_DRV now? FORCE_EN_DRV_LOW 0; with WD_EN
 * (8.7.1.193) the watchdog out of the Long Window, WD_FIRST_OK 1 and
 * WD_FAIL_CNT <= WD_FAIL_TH; per enabled ESM (ESM_x_EN, 8.7.1.141/150)
 * ESM_x_START 1, ESM_x_RST_INT 0 and (ESM_x_FAIL_INT 0 or ESM_x_ENDRV 0).
 */
/* HW-VERIFY(pmic): the ENABLE_DRV gate ignores the clause "all other interrupt (status) bits are cleared" of WD_EN and ESM_x_EN; only the watchdog's and the enabled ESMs' own conditions and FORCE_EN_DRV_LOW refuse the write; TI: SLVSEA7B 8.7.1.193 WD_THR_CFG.WD_EN and 8.7.1.141 ESM_MCU_MODE_CFG.ESM_MCU_EN add "all other interrupt bits are cleared" without saying which bits (other than what), Figure 8-27 says "if no other error-flags are set"; check: on the EVM with the watchdog disabled (0x4c:0x09 bit 6 = 0) and the ESMs off, leave BIST_PASS_INT (0x66 bit 0) pending, write 0x80 = 01h and read 0x80: 01h means pending interrupts do not block it (as modelled), 00h that they do */
static bool tps6594_en_drv_allowed(TPS6594State *s)
{
    uint8_t *r = s->regs[0], *p4 = s->regs[4];

    if (r[R_ENABLE_DRV_STAT] & ENABLE_DRV_STAT_FORCE_LOW) {
        return false;
    }
    if (p4[R_WD_THR_CFG] & WD_EN) {
        int fail_th = (p4[R_WD_THR_CFG] >> 3) & 7;

        if ((s->wd_state != TPS6594_WD_WIN1 &&
             s->wd_state != TPS6594_WD_WIN2) ||
            !(p4[R_WD_FAIL_CNT_REG] & WD_FIRST_OK) ||
            (p4[R_WD_FAIL_CNT_REG] & 0x0f) > fail_th) {
            return false;
        }
    }
    for (int x = 0; x < 2; x++) {
        uint8_t mode = r[R_ESM_MODE_CFG(x)];

        if (!(mode & ESM_MODE_EN)) {
            continue;
        }
        if (!(r[R_ESM_START(x)] & 1) || (r[R_INT_ESM] & ESM_RST(x)) ||
            ((r[R_INT_ESM] & ESM_FAIL(x)) && (mode & ESM_MODE_ENDRV))) {
            return false;
        }
    }
    return true;
}

static void tps6594_warm_reset(TPS6594State *s, uint8_t pins, int64_t low_ns,
                               bool recov)
{
    uint8_t *r = s->regs[0];

    if (recov) {
        uint8_t cnt = MIN((r[R_RECOV_CNT_REG_1] & 0x0f) + 1, 15);

        r[R_RECOV_CNT_REG_1] = (r[R_RECOV_CNT_REG_1] & ~0x0f) | cnt;
        if (cnt > (r[R_RECOV_CNT_REG_2] & 0x0f)) {
            /*
             * SLVUCI2A 5.3.3 note: "If the recovery counter exceeds the
             * recovery count threshold the PMIC stays in the safe recovery
             * state"; tps6594_safe() sets RECOV_CNT_INT and stays.
             */
            /* HW-VERIFY(pmic): a warm reset (ESM_MCU or watchdog error) that takes RECOV_CNT above RECOV_CNT_THR goes to SAFE_RECOVERY by TO_SAFE_ORDERLY (rails down in the ordered steps) and stays there with RECOV_CNT_INT; TI: SLVUCI2A 5.3.3 note says only that the PMIC "stays in the safe recovery state", silent on the sequence that leads there; check: on the EVM write RECOV_CNT_THR 1 (0x48:0x84 = 01h), make two ESM_MCU errors (MCU_SAFETY_ERRORn low with the ESM started) and scope LDO3 and BUCK5 at the second: BUCK5 1 ms after LDO3 is ORDERLY, together SEVERE */
            tps6594_force_en_drv_low(s);
            tps6594_safe(s, false);
            return;
        }
        tps6594_force_en_drv_low(s);
        tps6594_restore_vout(s);
    }
    if (pins & MISC_NRSTOUT) {
        tps6594_wd_stop(s);
    }
    r[R_MISC_CTRL] &= ~pins;
    s->nrst_low |= pins;
    tps6594_update_pins(s);
    timer_mod(s->nrst_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + low_ns);
}

/* ESM_MCU error or watchdog error: Table 5-1 6, 7, 9, 10 */
/* HW-VERIFY(board): after an ESM_MCU or watchdog error in ACTIVE (ACTIVE_TO_WARM) PMIC-A holds nRSTOUT and nRSTOUT_SOC low for 2 ms and releases both together, as MCU_TO_WARM does for nRSTOUT, and after an ESM_SoC error it holds nRSTOUT_SOC low for 200 us; TI: SLVUCI2A Figure 5-4 (ACTIVE_TO_WARM) has nRSTOUT and nRSTOUT_SOC low at 0 us and high at 2000 us, 5.3.6 and Figure 5-8 MCU_PORz high after 2 ms for MCU_TO_WARM, Figure 5-5 200 us for ESM_SOC_ERROR, all for TI's TPS6594133A-Q1 power design for J784S4, which the EVM's PMIC-A is taken to follow (the EVM schematic is not held); check: scope H_MCU_PORz_1V8 and H_SOC_PORz_1V8 on the EVM while the PMIC watchdog expires or an ESM error is forced, and measure the low times and the order of release; resets the board */
static void tps6594_mcu_error(TPS6594State *s)
{
    if (s->fsm_state == TPS6594_FSM_ACTIVE) {
        tps6594_warm_reset(s, MISC_NRSTOUT | MISC_NRSTOUT_SOC,
                           2 * SCALE_MS, true);
    } else if (s->fsm_state == TPS6594_FSM_MCU_ONLY ||
               s->fsm_state == TPS6594_FSM_PWR_SOC_ERR) {
        tps6594_warm_reset(s, MISC_NRSTOUT, 2 * SCALE_MS, true);
    }
}

static void tps6594_nrst_release(void *opaque)
{
    TPS6594State *s = opaque;
    uint8_t *r = s->regs[0];
    uint8_t pins = s->nrst_low;

    s->nrst_low = 0;
    if (s->fsm_state != TPS6594_FSM_ACTIVE) {
        pins &= MISC_NRSTOUT;           /* MCU ONLY: the SoC stays off */
        if (s->fsm_state != TPS6594_FSM_MCU_ONLY &&
            s->fsm_state != TPS6594_FSM_PWR_SOC_ERR) {
            pins = 0;
        }
    }
    r[R_MISC_CTRL] |= pins;
    if (pins & MISC_NRSTOUT) {
        r[R_ENABLE_DRV_STAT] &= ~ENABLE_DRV_STAT_FORCE_LOW;
    }
    tps6594_update_pins(s);
    if (pins & MISC_NRSTOUT) {
        tps6594_wd_start(s);            /* 8.3.11.2: at nRSTOUT release */
    }
}

/*
 * SAFE_RECOVERY (8.4.1.1, 8.4.1.3): an immediate (severe) or orderly
 * shutdown, MCU power error. Below the recovery threshold (RECOV_CNT_THR,
 * RECOV_CNT_REG_2) the device returns through INIT once no fault with a
 * live status is active, incrementing RECOV_CNT; at the threshold it
 * sets RECOV_CNT_INT and stays until a power cycle (the power-off output
 * goes high). The recovery waits 16 ms (TO_SAFE_ORDERLY, SLVUCI2A 5.3.2)
 * or 516 ms (TO_SAFE_SEVERE's 16 ms and 500 ms, 5.3.1).
 */
static void tps6594_safe(TPS6594State *s, bool severe)
{
    uint8_t *r = s->regs[0];

    if (s->fsm_state == TPS6594_FSM_SAFE_RECOVERY) {
        return;
    }
    s->fsm_severe = severe;
    timer_del(s->fsm_timer);
    s->safe_stuck = (r[R_RECOV_CNT_REG_1] & 0x0f) >=
                    (r[R_RECOV_CNT_REG_2] & 0x0f);
    if (s->safe_stuck) {
        tps6594_raise(s, R_INT_MODERATE_ERR, 1 << 3);   /* RECOV_CNT_INT */
    }
    tps6594_seq_start(s, severe ? TPS6594_SEQ_TO_SAFE_SEVERE :
                      TPS6594_SEQ_TO_SAFE_ORDERLY,
                      TPS6594_FSM_SAFE_RECOVERY);
}

static uint64_t tps6594_live_faults(TPS6594State *s);

/*
 * SAFE_RECOVERY's recovery, at the end of the TO_SAFE sequence and then
 * every 16 ms while the cause is there ("If the error cannot be recovered
 * ... stays"): INIT (the register load, RECOV_CNT + 1), then "Recovery
 * from Immediate and Orderly Shutdown", an ON request (Table 8-17), to
 * STARTUP_DEST.
 */
static void tps6594_fsm_timer(void *opaque)
{
    TPS6594State *s = opaque;
    uint8_t cnt;

    if (s->fsm_state != TPS6594_FSM_SAFE_RECOVERY || s->seq ||
        s->safe_stuck) {
        return;
    }
    /* a missing external clock is a warning: the internal one runs */
    if ((tps6594_live_faults(s) & ~(1ULL << TPS6594_FAULT_EXT_CLK)) ||
        tps6594_gpio_low_trig(s, 9)) {
        timer_mod(s->fsm_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  16 * SCALE_MS);
        return;
    }
    cnt = s->regs[0][R_RECOV_CNT_REG_1] & 0x0f;
    tps6594_load_defaults(s, false);    /* INIT */
    s->regs[0][R_RECOV_CNT_REG_1] = MIN(cnt + 1, 15);
    tps6594_regs_off(s);
    tps6594_init_regs(s);
    tps6594_update_int(s);
    s->fsm_state = TPS6594_FSM_STANDBY;
    tps6594_goto(s, tps6594_startup_dest(s));
}

/*
 * The FSM error triggers of FSM_TRIG_SEL_1/2 (8.7.1.62-63, 8.4.1.3.1):
 * 0 immediate shutdown, 1 orderly shutdown, 2 MCU power error, 3 SOC
 * power error; each sets its INT_FSM_ERR bit (unless masked).
 */
static void tps6594_fsm_error(TPS6594State *s, int trig)
{
    static const uint8_t bit[4] = {
        FSM_IMM_SHUTDOWN, FSM_ORD_SHUTDOWN, FSM_MCU_PWR_ERR, FSM_SOC_PWR_ERR,
    };

    tps6594_raise(s, R_INT_FSM_ERR, bit[trig & 3]);
    if ((trig & 3) == 3) {
        /* SOC power error: ACTIVE -> PWR_SOC_ERR (PWR_SOC_ERROR, 5.3.5) */
        if (s->fsm_state == TPS6594_FSM_ACTIVE) {
            tps6594_goto(s, TPS6594_FSM_PWR_SOC_ERR);
        }
        return;
    }
    /* HW-VERIFY(pmic): an MCU power error (FSM_TRIG_SEL 2) runs TO_SAFE_ORDERLY (rails down in steps, recovery 16 ms after), an immediate shutdown TO_SAFE_SEVERE; TI: SLVUCI2A Table 5-1 lists MCU Power Error (priority 1) between Immediate Shutdown (TO_SAFE_SEVERE) and GPIO10 Low (TO_SAFE_ORDERLY) with its sequence cell shared, which as printed may also read as TO_SAFE_SEVERE; check: on the EVM force an undervoltage on an MCU-group rail (bench) and scope LDO1 and BUCK5: all at once is SEVERE, BUCK5 1 ms after LDO3 is ORDERLY */
    tps6594_safe(s, (trig & 3) == 0);
}

/*
 * Fault conditions (Table 8-6) a test or board sets with the "fault"
 * property ("<name>=1" active, "<name>=0" gone): 0-35 rail r (0-4 BUCK1-5,
 * 5-8 LDO1-4) * 4 + 0 OV, 1 UV, 2 SC, 3 ILIM; 36 VCCA OV, 37 VCCA UV;
 * then the others below. Each sets its live status bit while active (where
 * Table 8-6 has one: the interrupt is then not cleared while it is active)
 * and its interrupt (unless masked), and starts the FSM trigger Table 8-6
 * gives: rail faults per their group (RAIL_SEL) and x_RAIL_TRIG (ILIM only
 * with EN_ILIM_FSM_CTRL; SC also disables the rail), the severe and
 * moderate errors per SEVERE_ERR_TRIG / MODERATE_ERR_TRIG, warnings none.
 * The rail monitors act only with their VMON_EN bit (BUCKn/LDOn_CTRL bit
 * 4, VCCA_VMON_CTRL bit 0).
 */
enum { TF_WARN, TF_SEVERE, TF_MODERATE };
typedef struct TPS6594Fault {
    const char *name;
    uint8_t int_reg, int_bit, stat_reg, stat_bit, kind;
} TPS6594Fault;

#define TPS6594_FAULT_OTHER 38
static const TPS6594Fault tps6594_faults_other[] = {
    { "twarn", R_INT_MISC, 3, 0x74, 3, TF_WARN },
    { "tsd-ord", R_INT_MODERATE_ERR, 0, 0x75, 0, TF_MODERATE },
    { "tsd-imm", R_INT_SEVERE_ERR, 0, 0x76, 0, TF_SEVERE },
    { "vcca-ovp", R_INT_SEVERE_ERR, 1, 0x76, 1, TF_SEVERE },
    { "ext-clk", R_INT_MISC, 1, 0x74, 1, TF_WARN },
    { "bist-fail", R_INT_MODERATE_ERR, 1, 0, 0, TF_MODERATE },
    { "reg-crc-err", R_INT_MODERATE_ERR, 2, 0, 0, TF_MODERATE },
    { "spmi-err", R_INT_MODERATE_ERR, 4, 0, 0, TF_MODERATE },
    { "npwron-long", R_INT_MODERATE_ERR, 5, 0, 0, TF_MODERATE },
    { "nint-readback", R_INT_MODERATE_ERR, 6, 0x77, 1, TF_MODERATE },
    { "nrstout-readback", R_INT_MODERATE_ERR, 7, 0x77, 2, TF_MODERATE },
    { "en-drv-readback", R_INT_READBACK_ERR, 0, 0x77, 0, TF_WARN },
    { "nrstout-soc-readback", R_INT_READBACK_ERR, 3, 0x77, 3, TF_WARN },
    { "pfsm-err", R_INT_SEVERE_ERR, 2, 0, 0, TF_SEVERE },
    { "comm-frm-err", R_INT_COMM_ERR, 0, 0, 0, TF_WARN },
    { "comm-crc-err", R_INT_COMM_ERR, 1, 0, 0, TF_WARN },
    { "i2c2-crc-err", R_INT_COMM_ERR, 5, 0, 0, TF_WARN },
};
#define TPS6594_FAULTS (TPS6594_FAULT_OTHER + ARRAY_SIZE(tps6594_faults_other))

static const char *const tps6594_rail_names[TPS6594_RAILS] = {
    "buck1", "buck2", "buck3", "buck4", "buck5", "ldo1", "ldo2", "ldo3", "ldo4",
};
static const char *const tps6594_rail_fault_names[4] = {
    "ov", "uv", "sc", "ilim",
};

/* The fault's interrupt and status bit; false: no live status */
static bool tps6594_fault_bits(int f, uint8_t *int_reg, uint8_t *int_bit,
                               uint8_t *stat_reg, uint8_t *stat_bit)
{
    if (f < 36) {
        int rail = f / 4, t = f % 4;
        int sh = (rail < 5 ? rail % 2 : (rail - 5) % 2) * 4;

        *int_reg = rail < 5 ? R_INT_BUCK1_2 + rail / 2 :
                   R_INT_LDO1_2 + (rail - 5) / 2;
        *int_bit = sh + t;
        *stat_reg = rail < 5 ? 0x6d + rail / 2 : 0x70 + (rail - 5) / 2;
        *stat_bit = sh + t;
        return t != 2;                  /* SC: no live status */
    }
    if (f < TPS6594_FAULT_OTHER) {
        *int_reg = R_INT_VMON;
        *int_bit = *stat_bit = f - 36;
        *stat_reg = 0x72;
        return true;
    }
    {
        const TPS6594Fault *o = &tps6594_faults_other[f - TPS6594_FAULT_OTHER];

        *int_reg = o->int_reg;
        *int_bit = o->int_bit;
        *stat_reg = o->stat_reg;
        *stat_bit = o->stat_bit;
        return o->stat_reg != 0;
    }
}

static uint64_t tps6594_live_faults(TPS6594State *s)
{
    uint64_t m = 0;

    for (int f = 0; f < TPS6594_FAULTS; f++) {
        uint8_t a, b, c, d;

        if ((s->faults & (1ULL << f)) && tps6594_fault_bits(f, &a, &b, &c, &d)) {
            m |= 1ULL << f;
        }
    }
    return m;
}

static bool tps6594_rail_fault(TPS6594State *s, int rail)
{
    return (s->faults >> (rail * 4)) & 3;      /* OV or UV */
}

/* The bits of an interrupt register a live fault keeps set (Table 8-6) */
static uint8_t tps6594_int_live(TPS6594State *s, uint8_t reg)
{
    uint64_t live = tps6594_live_faults(s);
    uint8_t m = 0;

    for (int f = 0; f < TPS6594_FAULTS; f++) {
        uint8_t ir, ib, sr, sb;

        if ((live & (1ULL << f)) && tps6594_fault_bits(f, &ir, &ib, &sr, &sb) &&
            ir == reg) {
            m |= 1 << ib;
        }
    }
    return m;
}

static void tps6594_set_fault(TPS6594State *s, int f, bool active)
{
    uint8_t *r = s->regs[0];
    uint8_t ir, ib, sr, sb;
    bool live = tps6594_fault_bits(f, &ir, &ib, &sr, &sb);
    int trig = -1;

    if (f < TPS6594_FAULT_OTHER) {
        bool vmon = f < 36 ? r[tps6594_rail_ctrl(f / 4)] & (1 << 4) :
                    r[R_VCCA_VMON_CTRL] & 1;

        if (active && !vmon) {
            return;                     /* comparators disabled */
        }
    }
    if (!active) {
        s->faults &= ~(1ULL << f);
        if (live) {
            r[sr] &= ~(1 << sb);
        }
        tps6594_update_pins(s);         /* PGOOD */
        return;
    }
    if (live) {
        s->faults |= 1ULL << f;
        r[sr] |= 1 << sb;
    }
    tps6594_raise(s, ir, 1 << ib);
    if (f < 36) {
        int rail = f / 4, t = f % 4, grp = tps6594_rail_group(s, rail);

        if (t == 2) {
            r[tps6594_rail_ctrl(rail)] &= ~1;   /* SC: rail disabled */
        }
        if (grp && (t != 3 || (r[R_CONFIG_1] & CONFIG_1_EN_ILIM_FSM_CTRL))) {
            trig = (r[R_FSM_TRIG_SEL_1] >> (2 * (grp - 1))) & 3;
        }
    } else if (f < TPS6594_FAULT_OTHER) {
        int grp = (r[R_RAIL_SEL_1 + 2] >> 2) & 3;      /* VCCA_GRP_SEL */

        if (grp) {
            trig = (r[R_FSM_TRIG_SEL_1] >> (2 * (grp - 1))) & 3;
        }
    } else {
        switch (tps6594_faults_other[f - TPS6594_FAULT_OTHER].kind) {
        case TF_SEVERE:
            trig = r[R_FSM_TRIG_SEL_1] >> 6;
            break;
        case TF_MODERATE:
            trig = r[R_FSM_TRIG_SEL_2] & 3;
            break;
        }
    }
    tps6594_update_pins(s);             /* PGOOD */
    if (trig >= 0) {
        tps6594_fsm_error(s, trig);
    }
}

/*
 * 8.3.2.2: "Writing a RESERVED value to the LDOn_VSET[7:0] register bits
 * causes a LDOn_OV_INT or LDOn_UV_INT interrupt" (Table 8-4: LDO1-3 codes
 * 0x00-0x03 and 0x3B-0x3F); the rail's group trigger follows as for a
 * monitored OV/UV.
 */
/* HW-VERIFY(pmic): a reserved LDO1-3 VSET code raises the UV interrupt for 00h-03h and the OV interrupt for 3Bh-3Fh, once at the write, without a live STAT bit and whether or not LDOn_VMON_EN is set, and starts the rail group's FSM trigger like a monitored fault; TI: SLVSEA7B 8.3.2.2 says only "causes a LDOn_OV_INT or LDOn_UV_INT interrupt", silent on which for which code, on the status bit, the monitor enable and the FSM; check: on the EVM with LDO1 out of its group (RAIL_SEL_2 bits 1:0 = 0, 0x48:0x42) and MASK_LDO1_2 0, write LDO1_VOUT (0x23) = 7Eh, read INT_LDO1_2 (0x6a) and STAT_LDO1_2 (0x70); repeat with 02h */
static void tps6594_vset_fault(TPS6594State *s, int rail, bool ov)
{
    uint8_t *r = s->regs[0];
    uint8_t ir, ib, sr, sb;
    int grp = tps6594_rail_group(s, rail);

    tps6594_fault_bits(rail * 4 + (ov ? 0 : 1), &ir, &ib, &sr, &sb);
    tps6594_raise(s, ir, 1 << ib);
    if (grp) {
        tps6594_fsm_error(s, (r[R_FSM_TRIG_SEL_1] >> (2 * (grp - 1))) & 3);
    }
}

static int tps6594_fault_by_name(const char *name)
{
    for (int f = 0; f < 36; f++) {
        g_autofree char *n = g_strdup_printf("%s-%s",
            tps6594_rail_names[f / 4], tps6594_rail_fault_names[f % 4]);

        if (!strcmp(n, name)) {
            return f;
        }
    }
    if (!strcmp(name, "vcca-ov")) {
        return 36;
    }
    if (!strcmp(name, "vcca-uv")) {
        return 37;
    }
    for (int i = 0; i < ARRAY_SIZE(tps6594_faults_other); i++) {
        if (!strcmp(name, tps6594_faults_other[i].name)) {
            return TPS6594_FAULT_OTHER + i;
        }
    }
    return -1;
}

static void tps6594_set_fault_prop(Object *obj, const char *value, Error **errp)
{
    TPS6594State *s = TPS6594(obj);
    g_auto(GStrv) kv = g_strsplit(value, "=", 2);
    int f = kv[0] ? tps6594_fault_by_name(kv[0]) : -1;

    if (f < 0 || !kv[1] || (strcmp(kv[1], "0") && strcmp(kv[1], "1"))) {
        error_setg(errp, "tps6594: fault '%s': want <name>=0|1", value);
        return;
    }
    tps6594_set_fault(s, f, kv[1][0] == '1');
}

static char *tps6594_get_fault_prop(Object *obj, Error **errp)
{
    TPS6594State *s = TPS6594(obj);

    return g_strdup_printf("0x%" PRIx64, s->faults);
}

static char *tps6594_get_state_prop(Object *obj, Error **errp)
{
    return g_strdup(tps6594_fsm_names[TPS6594(obj)->fsm_state]);
}

/*
 * Watchdog, data sheet 8.3.11 (page 4). Long Window at nRSTOUT release
 * (WD_LONGWIN: 0 80 ms, 1-0x40 n x 125 ms, 0x41-0xff 12 s + (n - 0x41) x
 * 4 s), held there while WD_PWRHOLD (set at the start when the
 * DISABLE_WDOG pin is high, 8.3.11.4); it leaves it on a TRIG_WDOG pulse
 * (trigger mode) or four WD_ANSWER writes (Q&A mode, 8.3.11.3); a time-out
 * sets WD_LONGWIN_TIMEOUT_INT and warm-resets. Then sequences of Window-1
 * and Window-2 ((WD_WINx + 1) x 0.55 ms); good and bad events (8.3.11.6,
 * 8.3.11.8.3.2) count WD_FAIL_CNT; above WD_FAIL_TH WD_FAIL_INT and EN_DRV
 * low; above WD_FAIL_TH + WD_RST_TH with WD_RST_EN WD_RST_INT and the
 * WD_ERROR trigger (a warm reset, Table 5-1 6/9). Nominal times (the
 * data sheet's +-5 % not modelled).
 */
static int64_t tps6594_wd_win_ns(uint8_t v)
{
    return (int64_t)((v & 0x7f) + 1) * 550 * SCALE_US;
}

static int64_t tps6594_wd_longwin_ns(uint8_t v)
{
    if (v == 0) {
        return 80 * SCALE_MS;
    }
    if (v <= 0x40) {
        return (int64_t)v * 125 * SCALE_MS;
    }
    return (12 + (int64_t)(v - 0x41) * 4) * NANOSECONDS_PER_SECOND;
}

static int tps6594_mux(int f, int a, int b, int c, int d)
{
    return f == 0 ? a : f == 1 ? b : f == 2 ? c : d;
}

/*
 * Question (Figure 8-25): two muxes per bit over the Markov chain x1-x4
 * and the question counter, selected by WD_QA_FDBK. The chain and counter
 * start at 0000 (question 0, the register's reset; 8.3.11.8.2 and its
 * note); the counter increments on a good event and clocks the chain when
 * it wraps; a chain of 0000 steps to x4 = 1 (Figure 8-25 note 1), else
 * shifts x1 <- feedback (WD_QA_LFSR polynomial), x2 <- x1, x3 <- x2, x4 <-
 * x3 (the figure's default sequence checks with x4 + x3 + 1).
 */
static uint8_t tps6594_wd_question(TPS6594State *s)
{
    int f = s->regs[4][R_WD_QA_CFG] >> 6;
    int x[5], c[4];
    uint8_t q;

    for (int i = 1; i <= 4; i++) {
        x[i] = (s->wd_lfsr >> (i - 1)) & 1;
    }
    for (int i = 0; i < 4; i++) {
        c[i] = (s->wd_qst_cnt >> i) & 1;
    }
    q = tps6594_mux(f, x[2], x[1], x[4], x[3]) ^
        tps6594_mux(f, c[1], c[0], c[3], c[2]);
    q |= (tps6594_mux(f, x[4], x[3], x[2], x[1]) ^
          tps6594_mux(f, c[3], c[2], c[1], c[0])) << 1;
    q |= (tps6594_mux(f, x[1], x[4], x[3], x[2]) ^
          tps6594_mux(f, c[0], c[3], c[2], c[1])) << 2;
    q |= (tps6594_mux(f, x[3], x[2], x[1], x[4]) ^
          tps6594_mux(f, c[2], c[1], c[0], c[3])) << 3;
    return q;
}

static void tps6594_wd_next_question(TPS6594State *s)
{
    s->wd_qst_cnt = (s->wd_qst_cnt + 1) & 0xf;
    if (s->wd_qst_cnt == 0) {
        uint8_t x = s->wd_lfsr;
        int x1 = x & 1, x2 = (x >> 1) & 1, x3 = (x >> 2) & 1, x4 = (x >> 3) & 1;
        int fb;

        switch ((s->regs[4][R_WD_QA_CFG] >> 4) & 3) {
        case 0:
            fb = x4 ^ x3;
            break;
        case 1:
            fb = x4 ^ x2;
            break;
        case 2:
            fb = x3 ^ x2;
            break;
        default:
            fb = x4 ^ x3 ^ x2;
            break;
        }
        s->wd_lfsr = x ? (fb | (x1 << 1) | (x2 << 2) | (x3 << 3)) : 1 << 3;
    }
}

/*
 * Reference answer byte (Figure 8-26) for question q and answer counter
 * cnt (3 = Answer-3 ... 0 = Answer-0); with WD_QA_FDBK 0 it gives Table
 * 8-9 (all 64 bytes checked).
 */
static uint8_t tps6594_wd_answer(uint8_t q, int cnt, int f)
{
    int q0 = q & 1, q1 = (q >> 1) & 1, q2 = (q >> 2) & 1, q3 = (q >> 3) & 1;
    int a1 = (cnt >> 1) & 1, a0 = cnt & 1;
    int b[8];
    uint8_t v = 0;

    b[0] = tps6594_mux(f, q0, q1, q2, q3) ^ tps6594_mux(f, q3, q2, q1, q0) ^ a1;
    b[1] = tps6594_mux(f, q0, q1, q2, q3) ^ tps6594_mux(f, q2, q1, q0, q3) ^
           q1 ^ a1;
    b[2] = tps6594_mux(f, q0, q3, q1, q1) ^ tps6594_mux(f, q3, q2, q1, q0) ^
           q1 ^ a1;
    b[3] = tps6594_mux(f, q2, q1, q0, q3) ^ tps6594_mux(f, q0, q3, q2, q1) ^
           q3 ^ a1;
    b[4] = tps6594_mux(f, q1, q0, q2, q3) ^ a0;
    b[5] = tps6594_mux(f, q3, q2, q1, q0) ^ a0;
    b[6] = tps6594_mux(f, q0, q3, q2, q1) ^ a0;
    b[7] = tps6594_mux(f, q2, q1, q0, q3) ^ a0;
    for (int i = 0; i < 8; i++) {
        v |= b[i] << i;
    }
    return v;
}

static void tps6594_wd_arm(TPS6594State *s, int64_t ns)
{
    timer_mod(s->wd_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ns);
}

static void tps6594_wd_stop(TPS6594State *s)
{
    s->wd_state = TPS6594_WD_OFF;
    timer_del(s->wd_timer);
}

static void tps6594_wd_longwin(TPS6594State *s)
{
    uint8_t *p4 = s->regs[4];

    /*
     * Figure 8-27, 8.3.11.1: entering the Long Window the device clears
     * WD_FAIL_CNT and WD_FIRST_OK, and ENABLE_DRV (the MCU sets it again
     * once out of the Long Window with a good sequence).
     */
    /* HW-VERIFY(pmic): WD_FIRST_OK reads 0 from the first Long Window after reset on (cleared at each Long Window entry), though the register's reset value is printed 1; TI: SLVSEA7B Figure 8-27 Long Window box "Device forces ENABLE_DRV=0 ... sets WD_FAIL_CNT[3:0]=4'b0000 and sets WD_FIRST_OK=0", 8.7.1.194 reset value of WD_FAIL_CNT_REG 20h; check: on the EVM right after a power-up read 0x4c:0x0a (00h if the model is right, 20h if the reset value holds in the Long Window) */
    p4[R_WD_FAIL_CNT_REG] &= ~(0x0f | WD_FIRST_OK);
    s->regs[0][R_ENABLE_DRV_REG] &= ~1;
    s->wd_state = TPS6594_WD_LONGWIN;
    s->wd_sync_writes = 0;
    s->wd_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (p4[R_WD_MODE_REG] & WD_PWRHOLD) {
        timer_del(s->wd_timer);
    } else {
        tps6594_wd_arm(s, tps6594_wd_longwin_ns(p4[R_WD_LONGWIN_CFG]));
    }
    trace_tps6594_wd(s->wd_state, p4[R_WD_FAIL_CNT_REG] & 0xf);
}

static void tps6594_wd_start(TPS6594State *s)
{
    if (!(s->regs[4][R_WD_THR_CFG] & WD_EN)) {
        tps6594_wd_stop(s);
        return;
    }
    for (int n = 0; n < 11; n++) {
        if (tps6594_pin_is_disable_wdog(s, n) && (s->pin_level & (1 << n))) {
            s->regs[4][R_WD_MODE_REG] |= WD_PWRHOLD;
        }
    }
    tps6594_wd_longwin(s);
}

static void tps6594_wd_seq_start(TPS6594State *s)
{
    s->wd_state = TPS6594_WD_WIN1;
    s->wd_answers = 0;
    s->wd_seq_bad = false;
    s->wd_seq_late = false;
    s->wd_seq_done = false;
    tps6594_wd_arm(s, tps6594_wd_win_ns(s->regs[4][R_WD_WIN1_CFG]));
}

static void tps6594_wd_bad(TPS6594State *s, uint8_t status)
{
    s->regs[4][R_WD_FAIL_CNT_REG] |= WD_BAD_EVENT;
    s->wd_seq_bad = true;
    tps6594_raise_wd(s, status);
}

static void tps6594_wd_seq_end(TPS6594State *s)
{
    uint8_t *p4 = s->regs[4];
    uint8_t cnt = p4[R_WD_FAIL_CNT_REG] & 0x0f;
    uint8_t thr = p4[R_WD_THR_CFG];
    int fail_th = (thr >> 3) & 7, rst_th = thr & 7;

    if (s->wd_seq_bad) {
        cnt = MIN(cnt + 1, 15);
    } else {
        cnt = cnt ? cnt - 1 : 0;
        if (p4[R_WD_MODE_REG] & WD_MODE_SELECT) {
            tps6594_wd_next_question(s);
        } else {
            p4[R_WD_FAIL_CNT_REG] |= WD_FIRST_OK;
        }
    }
    p4[R_WD_FAIL_CNT_REG] = (p4[R_WD_FAIL_CNT_REG] & ~(0x0f | WD_BAD_EVENT)) |
                            cnt;
    trace_tps6594_wd(s->wd_state, cnt);
    if (cnt > fail_th) {
        tps6594_raise_wd(s, WD_FAIL_INT);
        s->regs[0][R_ENABLE_DRV_REG] &= ~1;     /* EN_DRV low */
    }
    if (cnt > fail_th + rst_th && (thr & WD_RST_EN)) {
        tps6594_raise_wd(s, WD_RST_INT);
        tps6594_mcu_error(s);           /* WD_ERROR trigger */
        return;
    }
    if (p4[R_WD_MODE_REG] & WD_RETURN_LONGWIN) {
        tps6594_wd_longwin(s);
    } else {
        tps6594_wd_seq_start(s);
    }
}

static void tps6594_wd_timer(void *opaque)
{
    TPS6594State *s = opaque;
    uint8_t *p4 = s->regs[4];

    switch (s->wd_state) {
    case TPS6594_WD_LONGWIN:
        tps6594_raise_wd(s, WD_LONGWIN_TIMEOUT_INT);
        tps6594_mcu_error(s);
        break;
    case TPS6594_WD_WIN1:
        if ((p4[R_WD_MODE_REG] & WD_MODE_SELECT) && s->wd_answers < 3) {
            s->wd_seq_late = true;
            tps6594_wd_bad(s, WD_SEQ_ERR);
        }
        s->wd_state = TPS6594_WD_WIN2;
        tps6594_wd_arm(s, tps6594_wd_win_ns(p4[R_WD_WIN2_CFG]));
        break;
    case TPS6594_WD_WIN2:
        if (!s->wd_seq_done) {
            tps6594_wd_bad(s, WD_TIMEOUT);
        }
        tps6594_wd_seq_end(s);
        break;
    }
}

/* A watchdog trigger on the TRIG_WDOG pin (8.3.11.6), trigger mode */
static void tps6594_wd_trigger(TPS6594State *s)
{
    if (s->regs[4][R_WD_MODE_REG] & WD_MODE_SELECT) {
        return;
    }
    switch (s->wd_state) {
    case TPS6594_WD_LONGWIN:
        if (!(s->regs[4][R_WD_MODE_REG] & WD_PWRHOLD)) {
            tps6594_wd_seq_start(s);
        }
        break;
    case TPS6594_WD_WIN1:
        tps6594_wd_bad(s, WD_TRIG_EARLY);
        s->wd_seq_done = true;
        tps6594_wd_seq_end(s);
        break;
    case TPS6594_WD_WIN2:
        s->wd_seq_done = true;
        tps6594_wd_seq_end(s);
        break;
    }
}

/* A write to WD_ANSWER (8.3.11.8.3), Q&A mode */
static void tps6594_wd_answer_write(TPS6594State *s, uint8_t val)
{
    uint8_t *p4 = s->regs[4];
    int cnt;

    if (!(p4[R_WD_MODE_REG] & WD_MODE_SELECT) || s->wd_state == TPS6594_WD_OFF) {
        return;
    }
    if (s->wd_state == TPS6594_WD_LONGWIN) {
        if (!(p4[R_WD_MODE_REG] & WD_PWRHOLD) && ++s->wd_sync_writes == 4) {
            tps6594_wd_seq_start(s);
        }
        return;
    }
    cnt = 3 - (s->wd_answers & 3);
    if (val != tps6594_wd_answer(tps6594_wd_question(s), cnt,
                                 p4[R_WD_QA_CFG] >> 6)) {
        tps6594_wd_bad(s, WD_ANSW_ERR);
    }
    if (++s->wd_answers < 4) {
        return;
    }
    if (s->wd_state == TPS6594_WD_WIN1) {
        tps6594_wd_bad(s, WD_ANSW_EARLY);
    } else if (!s->wd_seq_late) {
        /* 8.3.11.8.3.2 note: 4 answers in the right windows, any value */
        p4[R_WD_FAIL_CNT_REG] |= WD_FIRST_OK;
    }
    s->wd_seq_done = true;
    tps6594_wd_seq_end(s);
}

/*
 * WD configuration locked outside the Long Window (8.3.11.2): WD_WIN1,
 * WD_WIN2, WD_LONGWIN, WD_MODE_SELECT, WD_RST_EN, WD_EN, WD_FAIL_TH,
 * WD_RST_TH.
 */
static uint8_t tps6594_wd_locked_bits(TPS6594State *s, uint8_t reg)
{
    if (s->wd_state != TPS6594_WD_WIN1 && s->wd_state != TPS6594_WD_WIN2) {
        return 0;
    }
    switch (reg) {
    case R_WD_WIN1_CFG:
    case R_WD_WIN2_CFG:
    case R_WD_LONGWIN_CFG:
    case R_WD_THR_CFG:
    case R_WD_QA_CFG:   /* 8.7.1.190: written only in the Long Window */
        return 0xff;
    case R_WD_MODE_REG:
        return WD_MODE_SELECT;
    }
    return 0;
}

static void tps6594_write_page4(TPS6594State *s, uint8_t reg, uint8_t val)
{
    uint8_t *p4 = s->regs[4];
    uint8_t old = p4[reg];
    uint8_t lock = tps6594_wd_locked_bits(s, reg);

    if ((val ^ old) & lock) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: watchdog register 0x%02x "
                      "bits 0x%02x locked outside the Long Window\n", reg,
                      (val ^ old) & lock);
        val = (val & ~lock) | (old & lock);
    }
    tps6594_store(s, reg, val);
    switch (reg) {
    case R_WD_ANSWER_REG:
        tps6594_wd_answer_write(s, val);
        break;
    case R_WD_LONGWIN_CFG:
        if (s->wd_state == TPS6594_WD_LONGWIN && timer_pending(s->wd_timer)) {
            int64_t end = s->wd_start_ns + tps6594_wd_longwin_ns(p4[reg]);

            if (end <= qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) {
                timer_del(s->wd_timer);     /* 8.3.11.2 note */
            } else {
                timer_mod(s->wd_timer, end);
            }
        }
        break;
    case R_WD_MODE_REG:
        if (s->wd_state == TPS6594_WD_LONGWIN &&
            ((old ^ p4[reg]) & WD_PWRHOLD)) {
            if (p4[reg] & WD_PWRHOLD) {
                timer_del(s->wd_timer);
            } else {
                tps6594_wd_longwin(s);
            }
        }
        break;
    case R_WD_THR_CFG:
        if ((old & WD_EN) && !(p4[reg] & WD_EN)) {
            tps6594_wd_stop(s);         /* out of the Long Window, off */
        } else if (!(old & WD_EN) && (p4[reg] & WD_EN) &&
                   s->wd_state == TPS6594_WD_OFF &&
                   (s->regs[0][R_MISC_CTRL] & MISC_NRSTOUT)) {
            tps6594_wd_longwin(s);
        }
        break;
    }
}

/*
 * RTC alarm and timer interrupts (8.3.10.3-4): checked at each second of
 * the running calendar while IT_ALARM or IT_TIMER is set: ALARM when
 * the calendar equals ALARM_SECONDS..ALARM_YEARS, TIMER at each new
 * second, minute, hour or day (EVERY); RTC_STATUS ALARM / TIMER, RTC_INT
 * in INT_STARTUP, and a wake-up (an ON request) from STANDBY, LP_STANDBY
 * (to STARTUP_DEST), MCU ONLY and RETENTION (to ACTIVE).
 */
static void tps6594_rtc_arm(TPS6594State *s)
{
    uint8_t *r = s->regs[0];

    if ((r[R_RTC_CTRL_1] & RTC_CTRL_1_STOP_RTC) &&
        ((r[R_RTC_INTERRUPTS] & (RTC_INT_IT_ALARM | RTC_INT_IT_TIMER)) ||
         s->rtc_round_at)) {
        timer_mod(s->rtc_timer, tps6594_rtc_next_tick(s) + SCALE_US);
    } else {
        timer_del(s->rtc_timer);
    }
}

static void tps6594_rtc_tick(void *opaque)
{
    TPS6594State *s = opaque;
    uint8_t *r = s->regs[0];
    uint8_t t[RTC_TIME_REGS];
    uint8_t irq = r[R_RTC_INTERRUPTS];
    uint8_t set = 0;

    tps6594_rtc_now(s, t);
    if (irq & RTC_INT_IT_TIMER) {
        int every = irq & 3;

        if (every == 0 || (t[0] == 0 && (every == 1 || (t[1] == 0 &&
            (every == 2 || t[2] == ((r[R_RTC_CTRL_1] &
             RTC_CTRL_1_MODE_12_24) ? 0x12 : 0)))))) {
            set |= RTC_STATUS_TIMER;
        }
    }
    if ((irq & RTC_INT_IT_ALARM) &&
        !memcmp(t, &r[R_ALARM_SECONDS], R_ALARM_YEARS - R_ALARM_SECONDS + 1)) {
        set |= RTC_STATUS_ALARM;
    }
    if (set) {
        /*
         * An ON request (Table 8-17; SLVUCI2A Table 5-1 15, 6.2.3, 6.3):
         * pending while the status bit is, as STARTUP_INT (8.4.1.2.4.1).
         */
        r[R_RTC_STATUS] |= set;
        if (tps6594_lp_standby(s)) {
            tps6594_lp_wakeup(s, -1, false);    /* RTC domain: kept */
        } else {
            tps6594_update_int(s);
            tps6594_fsm_eval(s);
        }
    }
    tps6594_rtc_arm(s);
}

/*
 * ESM PWM mode (8.3.12.1.2): pulse widths against HMIN/HMAX/LMIN/LMAX
 * ((n + 1) x 15 us); a pulse outside them, or a level held past the max,
 * is a bad event (ERR_CNT + 2, max 31), a good low pulse followed by a
 * good high pulse (or the reverse) a good event (- 1); the ESM error is
 * ERR_CNT > ESM_x_ERR_CNT_TH. ESM_x_START = 0 clears the counter.
 */
static int64_t tps6594_esm_th_ns(uint8_t v)
{
    return (int64_t)(v + 1) * ESM_PWM_STEP_NS;
}

static bool tps6594_esm_pwm(TPS6594State *s, int x)
{
    return s->regs[0][R_ESM_MODE_CFG(x)] & ESM_MODE_PWM;
}

static void tps6594_esm_eval(TPS6594State *s, int x);

static void tps6594_esm_pwm_arm(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];
    int64_t base = s->esm_edge_ns[x] >= 0 ? s->esm_edge_ns[x] :
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    timer_mod(s->esm_pwm_timer[x], base + tps6594_esm_th_ns(
              r[s->esm_pin[x] ? R_ESM_HMAX(x) : R_ESM_LMAX(x)]));
}

static void tps6594_esm_count(TPS6594State *s, int x, bool good)
{
    uint8_t *c = &s->regs[0][R_ESM_ERR_CNT(x)];

    *c = good ? (*c ? *c - 1 : 0) : MIN(*c + 2, 31);
    tps6594_esm_eval(s, x);
}

static void tps6594_esm_pwm_edge(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    bool was_high = !s->esm_pin[x];     /* the pulse that just ended */

    if (s->esm_edge_ns[x] >= 0) {
        int64_t d = now - s->esm_edge_ns[x];
        int64_t lo = tps6594_esm_th_ns(r[was_high ? R_ESM_HMIN(x) :
                                         R_ESM_LMIN(x)]);
        int64_t hi = tps6594_esm_th_ns(r[was_high ? R_ESM_HMAX(x) :
                                         R_ESM_LMAX(x)]);

        if (d < lo || d > hi) {
            s->esm_prev_good[x] = false;
            tps6594_esm_count(s, x, false);
        } else if (s->esm_prev_good[x]) {
            s->esm_prev_good[x] = false;
            tps6594_esm_count(s, x, true);
        } else {
            s->esm_prev_good[x] = true;
        }
    }
    s->esm_edge_ns[x] = now;
    tps6594_esm_pwm_arm(s, x);
}

static void tps6594_esm_pwm_timeout(TPS6594State *s, int x)
{
    if (!tps6594_esm_pwm(s, x) || !(s->regs[0][R_ESM_START(x)] & 1)) {
        return;
    }
    /* held past the max: a bad event, the duration counter restarts */
    s->esm_prev_good[x] = false;
    s->esm_edge_ns[x] = -1;
    tps6594_esm_pwm_arm(s, x);
    tps6594_esm_count(s, x, false);
}

static void tps6594_esm_pwm_timer_mcu(void *opaque)
{
    tps6594_esm_pwm_timeout(opaque, 0);
}

static void tps6594_esm_pwm_timer_soc(void *opaque)
{
    tps6594_esm_pwm_timeout(opaque, 1);
}


/*
 * ESM_MCU (x = 0, input nERR_MCU) and ESM_SoC (x = 1, nERR_SoC) in level
 * mode, data sheet SLVSEA7B 8.3.12.1 and 8.3.12.1.1: a started ESM
 * (ESM_x_START with ESM_x_EN) that sees its pin low for the deglitch time
 * sets ESM_x_PIN_INT (unless masked) and runs delay-1 (DELAY1 x 2.048 ms);
 * if the pin is still low or PIN_INT still set when it elapses, FAIL_INT
 * (unless masked) and delay-2, or at once if DELAY2 is 0; at its end
 * START clears, FAIL_INT and RST_INT set (each unless masked) and the
 * ESM_x_RST trigger pulls the reset pins low (Table 8-6): ESM_SoC
 * nRSTOUT_SOC only, ESM_MCU nRSTOUT and nRSTOUT_SOC. The masks gate the
 * interrupt bits only, not the trigger: Table 8-6 lists ESM_x_RST as the
 * FSM trigger apart from the "mask for interrupt" column, Figure 8-28
 * sends the trigger to the FSM and sets ESM_x_RST_INT only "if
 * ESM_x_RST_MASK=0", 8.3.9: a masked interrupt bit is not updated. What
 * the pins reset is the board's wiring ("nrstout", "nrstout-soc", active
 * low). The pin high with the bits cleared before a delay ends stops the
 * procedure.
 */
static bool tps6594_esm_started(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];

    bool start = r[R_ESM_START(x)] & 1;

    return start && (r[R_ESM_MODE_CFG(x)] & ESM_MODE_EN);
}

/* level mode: the pin low; PWM mode: ERR_CNT above ESM_x_ERR_CNT_TH */
static bool tps6594_esm_error(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];

    if (tps6594_esm_pwm(s, x)) {
        return (r[R_ESM_ERR_CNT(x)] & 0x1f) > (r[R_ESM_MODE_CFG(x)] & 0x0f);
    }
    return !s->esm_pin[x];
}

static void tps6594_esm_arm(TPS6594State *s, int x, uint8_t delay)
{
    timer_mod(s->esm_timer[x], qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              (s->esm_stage[x] == 0 && !tps6594_esm_pwm(s, x) ?
               ESM_DEGLITCH_NS : 0) +
              (int64_t)delay * ESM_DELAY_STEP_NS);
}

static void tps6594_esm_eval(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];
    bool error = tps6594_esm_error(s, x);

    if (!tps6594_esm_started(s, x)) {
        timer_del(s->esm_timer[x]);
        timer_del(s->esm_pwm_timer[x]);
        s->esm_stage[x] = 0;
        return;
    }
    if (s->esm_stage[x] == 0) {
        if (error) {
            tps6594_raise(s, R_INT_ESM, ESM_PIN(x));
            tps6594_esm_arm(s, x, r[R_ESM_DELAY1(x)]);
            s->esm_stage[x] = 1;
        }
    } else if (!error &&
               !(r[R_INT_ESM] & (ESM_PIN(x) | ESM_FAIL(x)))) {
        timer_del(s->esm_timer[x]);
        s->esm_stage[x] = 0;
    }
    trace_tps6594_esm(x, s->esm_pin[x], s->esm_stage[x]);
}

/* HW-VERIFY(board): with what TI's U-Boot esm_pmic.c writes (ESM_MCU_MODE_CFG 60h, ESM_MCU_START 01h, the delay registers untouched) ESM_MCU_DELAY1_REG (90h) and ESM_MCU_DELAY2_REG (91h) are 0 on the EVM, so PMIC-A pulls nRSTOUT and nRSTOUT_SOC low one 15 us deglitch time after nERR_MCU falls, with no delay-1 or delay-2 interval in which software could clear the error; TI: data sheet SLVSEA7B 8.3.12.1.1 gives the procedure and the intervals as DELAYx times 2.048 ms; the two delay registers' values in the EVM's NVM were not checked against SLVUCI2A in this pass (the data sheet's reset is 0); check: in U-Boot on the EVM i2c dev 0 then i2c md 0x48 0x8f 4 (01 00 00 60 if right); then force MCU_SAFETY_ERRORn low (the safety area's MCU_ESM0 checks) with a scope on that pin and on H_MCU_PORz_1V8: the reset about 15 us after the edge means the model is right; resets the board */
static void tps6594_esm_expired(TPS6594State *s, int x)
{
    uint8_t *r = s->regs[0];

    /*
     * Delay-1 elapsed with the error still there: ESM_x_ENDRV = 1 clears
     * ENABLE_DRV (data sheet SLVSEA7B 8.3.12.1.1 step 4, Table 8-162 bit 5).
     */
    if (s->esm_stage[x] == 1 && (r[R_ESM_MODE_CFG(x)] & ESM_MODE_ENDRV)) {
        r[R_ENABLE_DRV_REG] &= ~1;
    }
    if (s->esm_stage[x] == 1 && r[R_ESM_DELAY2(x)]) {
        tps6594_raise(s, R_INT_ESM, ESM_FAIL(x));
        s->esm_stage[x] = 2;
        tps6594_esm_arm(s, x, r[R_ESM_DELAY2(x)]);
        return;
    }
    /* delay-2 elapsed (or skipped): ESM_x_RST, START cleared, re-init */
    r[R_ESM_START(x)] &= ~1;
    r[R_ESM_ERR_CNT(x)] = 0;
    timer_del(s->esm_pwm_timer[x]);
    tps6594_raise(s, R_INT_ESM, ESM_FAIL(x) | ESM_RST(x));
    s->esm_stage[x] = 0;
    trace_tps6594_esm_rst(x);
    qemu_log_mask(LOG_GUEST_ERROR, "tps6594: ESM_%s error: reset pins\n",
                  x ? "SOC" : "MCU");
    if (x) {
        /*
         * ESM SOC error in ACTIVE (SLVUCI2A Table 5-1 8, 5.3.4
         * ESM_SOC_ERROR): nRSTOUT_SOC low, high again after 200 us.
         */
        if (s->fsm_state == TPS6594_FSM_ACTIVE) {
            tps6594_warm_reset(s, MISC_NRSTOUT_SOC, NRST_PULSE_NS, false);
        }
    } else {
        tps6594_mcu_error(s);           /* ACTIVE_TO_WARM / MCU_TO_WARM */
    }
}

static void tps6594_esm_timer_mcu(void *opaque)
{
    tps6594_esm_expired(opaque, 0);
}

static void tps6594_esm_timer_soc(void *opaque)
{
    tps6594_esm_expired(opaque, 1);
}

/* GPIO in "nerr-mcu" / "nerr-soc": the pin level, 0 = error */
static void tps6594_set_nerr(void *opaque, int x, int level)
{
    TPS6594State *s = opaque;
    bool changed = s->esm_pin[x] != !!level;

    s->esm_pin[x] = level;
    if (changed && tps6594_esm_pwm(s, x) && tps6594_esm_started(s, x)) {
        tps6594_esm_pwm_edge(s, x);
    }
    tps6594_esm_eval(s, x);
    tps6594_update_pins(s);             /* GPIO_IN, GPIO interrupts */
}

static void tps6594_set_nerr_mcu(void *opaque, int n, int level)
{
    tps6594_set_nerr(opaque, 0, level);
}

static void tps6594_set_nerr_soc(void *opaque, int n, int level)
{
    tps6594_set_nerr(opaque, 1, level);
}

static uint8_t tps6594_read_reg(TPS6594State *s, uint8_t reg)
{
    uint8_t v = s->regs[s->page][reg];

    if (s->page == 4 && reg == R_WD_QUESTION_ANSW_CNT) {
        /* 8.7.1.186: WD_ANSW_CNT 5:4 (3 = Answer-3 expected), WD_QUESTION */
        v = ((3 - (s->wd_answers & 3)) << 4) | tps6594_wd_question(s);
    }
    if (s->page != 0) {
        trace_tps6594_read(s->page, reg, v);
        return v;
    }
    if (reg >= R_RTC_SECONDS && reg <= R_RTC_WEEKS) {
        v = tps6594_rtc_read_time(s, reg);
    }
    if (reg == R_RTC_CTRL_1 && tps6594_rtc_running(s)) {
        tps6594_rtc_ns(s);              /* a due ROUND_30S clears the bit */
        v = s->regs[0][reg];
    }
    if (reg == R_GPIO_IN_1) {
        v = s->pin_level & 0xff;
    }
    if (reg == R_GPIO_IN_2) {
        /* GPIO9-11, NPWRON_IN: the ENABLE/NPWRON pin */
        v = ((s->pin_level >> 8) & 0x07) |
            ((s->pin_level & (1 << PIN_ENABLE)) ? 1 << 3 : 0);
    }
    if (reg == R_ENABLE_DRV_STAT) {
        /*
         * Bits 2:0 are the levels of the NRSTOUT_SOC, NRSTOUT and EN_DRV
         * pins (8.7.1.123); EN_DRV is ENABLE_DRV unless FORCE_EN_DRV_LOW.
         */
        v &= ~0x07;
        v |= (s->regs[0][R_MISC_CTRL] & MISC_NRSTOUT_SOC) ? 1 << 2 : 0;
        v |= (s->regs[0][R_MISC_CTRL] & MISC_NRSTOUT) ? 1 << 1 : 0;
        if (!(v & ENABLE_DRV_STAT_FORCE_LOW)) {
            v |= s->regs[0][R_ENABLE_DRV_REG] & 1;
        }
    }
    if (reg == R_RTC_STATUS) {
        v &= ~RTC_STATUS_RUN;
        if (s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_STOP_RTC) {
            v |= RTC_STATUS_RUN;
        }
    }
    trace_tps6594_read(s->page, reg, v);
    return v;
}

static const TPS6594RegInfo *tps6594_reg_info(int page, uint8_t reg)
{
    if (page == 0) {
        return &tps6594_regs_p0[reg];
    }
    if (page == 4) {
        return &tps6594_regs_p4[reg];
    }
    return NULL;
}

/*
 * SERIAL_IF_CONFIG (page 1, 1Ah; Linux TPS6594_REG_SERIAL_IF_CONFIG 0x11a):
 * I2C1_SPI_CRC_EN bit 1, I2C2_CRC_EN bit 2.
 */
static bool tps6594_crc_on(TPS6594State *s, bool i2c2)
{
    return s->regs[1][R_P1_SERIAL_IF_CONFIG] &
           (i2c2 ? SERIAL_IF_I2C2_CRC_EN : SERIAL_IF_I2C1_CRC_EN);
}

/* COMM_ADR_ERR_INT (8.7.1.100): a write to a non-existing, protected or
 * read-only register address */
static void tps6594_adr_err(TPS6594State *s)
{
    /*
     * Table 8-6 note 5: an address error "only occur[s] in safety
     * applications if the interface CRC feature is enabled" (I2C1_SPI_CRC_EN
     * and I2C2_CRC_EN, both set by TRIGGER_I2C_2: crc_en).
     */
    if (tps6594_crc_on(s, s->in_i2c2)) {
        tps6594_raise(s, R_INT_COMM_ERR, s->in_i2c2 ? COMM_I2C2_ADR_ERR :
                                                      COMM_ADR_ERR);
    }
}

/*
 * A plain write: the data sheet's read-only (type R) fields keep their
 * value; a register outside SLVSEA7B 8.7 ("reserved locations ... should
 * not be modified") is ignored; a register whose function is not
 * modelled is stored and logged once under -d unimp.
 */
static void tps6594_store(TPS6594State *s, uint8_t reg, uint8_t val)
{
    const TPS6594RegInfo *ri = tps6594_reg_info(s->page, reg);
    uint8_t *r = s->regs[s->page];

    if (!ri) {
        r[reg] = val;                   /* page 1: no map in SLVSEA7B */
        return;
    }
    if (!ri->name) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: write 0x%02x to reserved "
                      "register 0x%02x of page %d ignored\n", val, reg,
                      s->page);
        tps6594_adr_err(s);
        return;
    }
    if (ri->ro == 0xff) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: write 0x%02x to read-only "
                      "register %s\n", val, ri->name);
        tps6594_adr_err(s);
        return;
    }
    if ((val ^ r[reg]) & ri->ro) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: %s: read-only bits 0x%02x "
                      "not written\n", ri->name, (val ^ r[reg]) & ri->ro);
    }
    r[reg] = (val & ~ri->ro) | (r[reg] & ri->ro);
    if (ri->unimp && !s->unimp_logged[s->page == 4][reg]) {
        s->unimp_logged[s->page == 4][reg] = true;
        qemu_log_mask(LOG_UNIMP, "tps6594: %s (page %d, 0x%02x) = 0x%02x "
                      "stored; its function is not modelled\n", ri->name,
                      s->page, reg, val);
    }
}

/*
 * 8.6.4.2: with REGISTER_LOCK locked, the page 0 user registers but the
 * ESM ones (0x8f-0xa0), the interrupt registers (0x5a-0x6c) and
 * REGISTER_LOCK itself are write protected.
 */
static bool tps6594_locked(TPS6594State *s, uint8_t reg)
{
    return (s->regs[0][R_REGISTER_LOCK] & 1) &&
           !(reg >= R_INT_TOP && reg <= R_INT_ESM) &&
           !(reg >= R_ESM_START(0) && reg <= R_ESM_ERR_CNT(1)) &&
           reg != R_REGISTER_LOCK;
}

static void tps6594_write_reg(TPS6594State *s, uint8_t reg, uint8_t val)
{
    uint8_t *r = s->regs[s->page];
    uint8_t old = r[reg];

    trace_tps6594_write(s->page, reg, val);
    if (s->page == 4 && reg == R_WD_ERR_STATUS) {
        /* all bits R/W1C (data sheet 8.7.1.192); WD_INT sums them */
        r[reg] &= ~val;
        tps6594_update_int(s);
        return;
    }
    if (s->page == 4) {
        tps6594_write_page4(s, reg, val);
        return;
    }
    if (s->page == 1 && reg == R_P1_SERIAL_IF_CONFIG) {
        /* the CRC, once on, stays on until a power cycle (Linux
         * tps6594-core.c tps6594_check_crc_mode) */
        val |= r[reg] & (SERIAL_IF_I2C1_CRC_EN | SERIAL_IF_I2C2_CRC_EN);
    }
    if (s->page != 0) {
        tps6594_store(s, reg, val);
        return;
    }
    if (tps6594_locked(s, reg)) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: write 0x%02x to 0x%02x "
                      "ignored: registers locked (REGISTER_LOCK)\n", val, reg);
        tps6594_adr_err(s);
        return;
    }

    if (tps6594_is_int_leaf(reg)) {
        /* W1C; a bit whose condition is still active stays (Table 8-6) */
        r[reg] &= ~(val & ~tps6594_int_live(s, reg));
        tps6594_update_int(s);
        if (reg == R_INT_ESM) {
            tps6594_esm_eval(s, 0);
            tps6594_esm_eval(s, 1);
        }
        /* the latched nPWRON requests end with their interrupts */
        if (reg == R_INT_STARTUP && (val & INT_STARTUP_NPWRON_START)) {
            s->npwron_on = false;
        }
        if (reg == R_INT_MODERATE_ERR && (val & INT_MODERATE_NPWRON_LONG)) {
            s->npwron_off = false;
        }
        if (reg == R_INT_GPIO1_8 || reg == R_INT_STARTUP ||
            reg == R_INT_MODERATE_ERR) {
            tps6594_fsm_eval(s);        /* ON / wake requests cleared */
        }
        return;
    }
    for (int x = 0; x < 2; x++) {
        if (reg > R_ESM_START(x) && reg <= R_ESM_START(x) + 7 &&
            (r[R_ESM_START(x)] & 1)) {
            qemu_log_mask(LOG_GUEST_ERROR, "tps6594: write 0x%02x to 0x%02x "
                          "ignored: ESM_%s started\n", val, reg,
                          x ? "SOC" : "MCU");
            tps6594_adr_err(s);
            return;
        }
        if (reg == R_ESM_START(x)) {
            r[reg] = val & 1;
            if (!(val & 1)) {
                r[R_ESM_ERR_CNT(x)] = 0;    /* 8.3.12.1.2.2 */
                timer_del(s->esm_pwm_timer[x]);
            } else if (!(old & 1) && tps6594_esm_pwm(s, x)) {
                /* 8.3.12.1.2.3: first edge awaited within HMAX / LMAX */
                s->esm_edge_ns[x] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
                s->esm_prev_good[x] = false;
                tps6594_esm_pwm_arm(s, x);
            }
            tps6594_esm_eval(s, x);
            return;
        }
    }

    switch (reg) {
    case R_INT_GPIO:
        /* GPIO9-11 bits 2:0 write-1-to-clear; bit 3 is a summary. */
        r[reg] &= ~(val & 0x07);
        tps6594_update_int(s);
        tps6594_fsm_eval(s);
        return;
    case R_INT_TOP:
    case R_INT_BUCK:
    case R_INT_LDO_VMON:
    case R_GPIO_IN_1:
    case R_GPIO_IN_2:
    case R_STAT_FIRST ... R_STAT_LAST:
    case R_RECOV_CNT_REG_1:
    /* 8.7.1.1-3: "can be programmed only by the manufacturer" */
    case R_DEV_REV:
    case R_NVM_CODE_1:
    case R_NVM_CODE_2:
    /* 8.7.1.149/158 ESM_x_ERR_CNT: type R (B-PMIC-4) */
    case 0x97:
    case 0xa0:
    /*
     * 8.7.1.123: FORCE_EN_DRV_LOW "read/write for PFSM and read-only for
     * I2C/SPI", SPMI_LPM_EN and the pin levels R: the whole register.
     */
    case R_ENABLE_DRV_STAT:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "tps6594: write 0x%02x to read-only register 0x%02x\n",
                      val, reg);
        tps6594_adr_err(s);
        return;
    case R_ENABLE_DRV_REG:
        if ((val & 1) && !(old & 1) && !tps6594_en_drv_allowed(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "tps6594: ENABLE_DRV 1 refused "
                          "(FORCE_EN_DRV_LOW, watchdog or ESM)\n");
            val &= ~1;
        }
        tps6594_store(s, reg, val);
        return;
    case R_RTC_RESET_STATUS:
        /* 8.7.1.176 RESET_STATUS_RTC: "can only be set to one" */
        tps6594_store(s, reg, val | (old & 1));
        return;
    case R_LDO1_VOUT ... R_LDO1_VOUT + 2: {
        /* LDO1-3 VSET bits 6:1; reserved codes (8.3.2.2, Table 8-4) */
        int c0 = (old >> 1) & 0x3f, c1 = (val >> 1) & 0x3f;
        int rail = 5 + reg - R_LDO1_VOUT;

        tps6594_store(s, reg, val);
        if (c1 <= 0x03 && c0 > 0x03) {
            tps6594_vset_fault(s, rail, false);
        } else if (c1 >= 0x3b && c0 < 0x3b) {
            tps6594_vset_fault(s, rail, true);
        }
        return;
    }
    case R_GPIO1_CONF ... R_GPIO_OUT_2:
        tps6594_store(s, reg, val);
        if (reg == R_NPWRON_CONF) {
            tps6594_enable_update(s);   /* ENABLE_POL, NPWRON_SEL */
        }
        tps6594_update_pins(s);
        return;
    case R_MISC_CTRL:
        /* NRSTOUT, NRSTOUT_SOC drive the reset pins (8.7.1.122) */
        tps6594_store(s, reg, val);
        tps6594_update_pins(s);
        if ((old ^ r[reg]) & MISC_SEL_EXT_CLK) {
            /*
             * 8.3.2.1.10: SEL_EXT_CLK = 1 with no clock on SYNCCLKIN (the
             * machine has none): EXT_CLK_INT, EXT_CLK_STAT while selected,
             * the internal clock goes on.
             */
            tps6594_set_fault(s, TPS6594_FAULT_EXT_CLK,
                              r[reg] & MISC_SEL_EXT_CLK);
        }
        return;
    case R_FSM_NSLEEP_TRIGGERS:
    case R_CONFIG_1:
    case R_FSM_TRIG_MASK_2 - 1 ... R_FSM_TRIG_MASK_3:
    case R_MASK_STARTUP:
        tps6594_store(s, reg, val);
        tps6594_fsm_eval(s);
        return;
    case R_RECOV_CNT_REG_2:
        if (val & (1 << 4)) {
            r[R_RECOV_CNT_REG_1] = 0;   /* RECOV_CNT_CLR, self-clearing */
        }
        r[reg] = val & 0x0f;
        return;
    case R_REGISTER_LOCK:
        /* 8.7.1.153: 0x9b unlocks, anything else locks; not stored */
        r[reg] = val != REGISTER_UNLOCK_KEY;
        return;
    /* HW-VERIFY(board): writing 1 to SOFT_REBOOT (PMIC-A page 0 register ABh bit 0) sets SOFT_REBOOT_INT (INT_STARTUP 65h bit 5) and pulls nRSTOUT and nRSTOUT_SOC low for 2 ms, the PMIC staying in its state and keeping every register; TI: data sheet SLVSEA7B 8.7.1.156 says only that the bit requests a soft reboot; what the TPS6594133A's NVM sequence does for it is not in SLVUCI2A's trigger table as read; check: in U-Boot on the EVM i2c dev 0, i2c mw 0x48 0xc9 0x5a (SCRATCH_PAD_REG_1), i2c mw 0x48 0x8e 0x0f (USER_SPARE_REGS, which no TI software writes), then i2c mw 0x48 0xab 1: the board resets (side effect); afterwards i2c md 0x48 0x65 1 shows bit 5 and i2c md 0x48 0x8e 1 still 0fh means the registers were kept as in the model, 00h means the PMIC reloaded them (went through INIT) */
    case R_SOFT_REBOOT_REG:
        if (val & 1) {
            /*
             * Not described beyond "request a soft reboot" (8.7.1.156);
             * chosen: SOFT_REBOOT_INT and a warm reset of MCU and SoC.
             */
            tps6594_raise(s, R_INT_STARTUP, 1 << 5);
            tps6594_warm_reset(s, MISC_NRSTOUT | MISC_NRSTOUT_SOC,
                               2 * SCALE_MS, false);
        }
        return;
    case R_FSM_I2C_TRIGGERS:
        /* bits 7:4 stored (I2C_5 GPIO, I2C_7 DDR retention); 3:0 pulses */
        r[reg] = val & 0xf0;
        if (val & TRIG_I2C_0) {
            /* TRIGGER_I2C_0 (Table 5-1 23): a pulse, taken or dropped */
            s->i2c0_req = true;
            tps6594_fsm_eval(s);
        }
        if ((val & (1 << 1)) && (s->fsm_state == TPS6594_FSM_ACTIVE ||
                                 s->fsm_state == TPS6594_FSM_MCU_ONLY)) {
            /* TRIGGER_I2C_1: run-time BIST, passes (BIST_PASS_INT) */
            tps6594_raise(s, R_INT_MISC, 1 << 0);
        }
        if ((val & (1 << 2)) && (s->fsm_state == TPS6594_FSM_ACTIVE ||
                                 s->fsm_state == TPS6594_FSM_MCU_ONLY)) {
            /*
             * TRIGGER_I2C_2 (SLVUCI2A Table 5-1 14 and note 4): the CRC on
             * I2C1 and I2C2, which is off for 2 ms.
             */
            s->regs[1][R_P1_SERIAL_IF_CONFIG] |= SERIAL_IF_I2C1_CRC_EN |
                                                 SERIAL_IF_I2C2_CRC_EN;
            s->i2c2_off_until = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                2 * SCALE_MS;
        }
        if (val & (1 << 3)) {
            qemu_log_mask(LOG_UNIMP, "tps6594: TRIGGER_I2C_3 (PFSM program "
                          "trigger) has no sequence in this NVM\n");
        }
        return;
    case R_RTC_SECONDS ... R_RTC_WEEKS:
        tps6594_rtc_write_time(s, reg, val);
        return;
    case R_RTC_CTRL_1:
        tps6594_rtc_write_ctrl_1(s, val);
        tps6594_rtc_arm(s);
        return;
    case R_RTC_INTERRUPTS:
        r[reg] = val & 0x0f;
        tps6594_rtc_arm(s);
        return;
    case R_RTC_STATUS:
        r[reg] = (r[reg] & ~(val & RTC_STATUS_W1C) & RTC_STATUS_W1C) |
                 (val & ~RTC_STATUS_W1C & ~RTC_STATUS_RUN);
        tps6594_update_int(s);
        tps6594_fsm_eval(s);            /* the RTC's ON request cleared */
        return;
    default:
        tps6594_store(s, reg, val);
        return;
    }
}

/*
 * GPIO1 = SCL_I2C2 (GPIO1_SEL 1h) and GPIO2 = SDA_I2C2 (GPIO2_SEL 2h, 3h;
 * 8.7.1.49-50): the I2C2 interface is on, page 4 is its alone (8.5).
 */
static bool tps6594_i2c2_pins(TPS6594State *s)
{
    return tps6594_gpio_sel(s, 0) == 1 &&
           (tps6594_gpio_sel(s, 1) == 2 || tps6594_gpio_sel(s, 1) == 3);
}

/*
 * The interface CRC: CRC-8, X8 + X2 + X + 1, initial value FFh, MSB first
 * (SLVSEA7B 8.5.1), as TI's Linux tps6594-i2c.c computes it (crc8 with
 * CRC8_INIT_VALUE, no final inversion).
 */
/* HW-VERIFY(pmic): the I2C CRC byte is CRC-8 0x07 from FFh, MSB first, without a final inversion (what TI's Linux tps6594-i2c.c computes and checks); TI: SLVSEA7B 8.5.1 lists "Result inversion is enabled", which would XOR the result with FFh; check: on the EVM write 0x48:0x85 (FSM_I2C_TRIGGERS) bit 2 (TRIGGER_I2C_2), then read DEV_REV (0x48:0x01) with a two-byte read: the second byte equals the uninverted crc8 of {90h, 01h, 91h, data} if the model is right, its complement if the data sheet is */
static uint8_t tps6594_crc8(const uint8_t *d, int n)
{
    uint8_t c = 0xff;

    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) {
            c = (c & 0x80) ? (c << 1) ^ 0x07 : c << 1;
        }
    }
    return c;
}

static void tps6594_xfer_event(TPS6594I2cXfer *x, enum i2c_event event)
{
    if (event == I2C_START_SEND) {
        x->have_ptr = false;
    }
    if (event == I2C_START_SEND || event == I2C_START_RECV) {
        x->crc_n = 0;
    }
}

/* A byte written over @x (I2C1 at @addr for s->page, or I2C2). */
static int tps6594_xfer_send(TPS6594State *s, TPS6594I2cXfer *x,
                             uint8_t addr, bool i2c2, uint8_t data)
{
    if (!x->have_ptr) {
        x->ptr = data;
        x->have_ptr = true;
        return 0;
    }
    if (!tps6594_crc_on(s, i2c2)) {
        tps6594_write_reg(s, x->ptr++, data);
        return 0;
    }
    if (x->crc_n == 0) {
        /* written only with its CRC (8.5.2.3 note: none, no write) */
        x->crc_data = data;
        x->crc_n = 1;
    } else if (x->crc_n == 1) {
        const uint8_t in[3] = { addr << 1, x->ptr, x->crc_data };

        x->crc_n = 2;
        if (tps6594_crc8(in, 3) == data) {
            tps6594_write_reg(s, x->ptr, x->crc_data);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "tps6594: I2C%d write 0x%02x to "
                          "0x%02x: CRC %02x wrong, not written\n", i2c2 + 1,
                          x->crc_data, x->ptr, data);
            tps6594_raise(s, R_INT_COMM_ERR,
                          i2c2 ? COMM_I2C2_CRC_ERR : COMM_CRC_ERR);
        }
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "tps6594: I2C%d write with CRC: "
                      "no auto-increment (8.5.2.4), byte 0x%02x ignored\n",
                      i2c2 + 1, data);
    }
    return 0;
}

static uint8_t tps6594_xfer_recv(TPS6594State *s, TPS6594I2cXfer *x,
                                 uint8_t addr, bool i2c2)
{
    if (!tps6594_crc_on(s, i2c2)) {
        return tps6594_read_reg(s, x->ptr++);
    }
    if (x->crc_n == 0) {
        x->crc_data = tps6594_read_reg(s, x->ptr);
        x->crc_n = 1;
        return x->crc_data;
    }
    if (x->crc_n == 1) {
        const uint8_t in[4] = { addr << 1, x->ptr, (addr << 1) | 1,
                                x->crc_data };

        x->crc_n = 2;
        return tps6594_crc8(in, 4);
    }
    /* HW-VERIFY(pmic): with the CRC on, a read past the data byte and its CRC returns FFh and the register pointer does not move; TI: SLVSEA7B 8.5.2.4 "auto increment feature does not support CRC protocol", silent on what the bus then reads; check: on the EVM with TRIGGER_I2C_2 set read three bytes from 0x48:0x01: the third reads FFh if the model is right */
    return 0xff;
}

/* HW-VERIFY(board): PMIC-A answers on wkup_i2c0 at 0x48-0x4b (pages 0-3) and on mcu_i2c0 at 0x12 (page 4, the watchdog, over its I2C2 interface), not at 0x4c, while GPIO1/GPIO2 are SCL_I2C2/SDA_I2C2 as its NVM sets them; TI: SLVSEA7B 8.5 "I2C1 interface no longer has access to the Watchdog registers" and 8.6.1 (page 4 at I2C2_ID), SLVUCI2A Table 4-11 (I2C2_ID 12h) and Table 2-5 (I2C2 to MCU_I2C0) for TI's power design; that the EVM wires I2C2 to MCU_I2C0 is not in a document held, and TI's Linux tps6594-i2c.c addresses page 4 at 0x4c; check: in U-Boot on the EVM i2c dev 0 then i2c probe (48-4b listed, 4c not), i2c dev 1 (MCU_I2C0 in U-Boot's numbering: check i2c bus) then i2c probe (12 listed) and i2c md 0x12 0x05 1 (WD_LONGWIN_CFG ffh) */
static bool tps6594_match(I2CSlave *candidate, uint8_t address,
                          bool broadcast, I2CNodeList *current_devs)
{
    TPS6594State *s = TPS6594(candidate);
    int page = address - candidate->address;

    if (!broadcast && !(page >= 0 && page < TPS6594_PAGES &&
                        tps6594_page_answers(page))) {
        return false;
    }
    if (!broadcast && page == 4 && tps6594_i2c2_pins(s)) {
        return false;   /* page 4 is I2C2's */
    }
    if (tps6594_lp_standby(s)) {
        return false;   /* LDOVINT off: the digital core is unpowered */
    }
    if (!broadcast) {
        s->page = page;
    }
    I2CNode *node = g_new(struct I2CNode, 1);
    node->elt = candidate;
    QLIST_INSERT_HEAD(current_devs, node, next);
    return true;
}

static int tps6594_event(I2CSlave *i2c, enum i2c_event event)
{
    TPS6594State *s = TPS6594(i2c);

    tps6594_xfer_event(&s->i2c1, event);
    return 0;
}

static int tps6594_send(I2CSlave *i2c, uint8_t data)
{
    TPS6594State *s = TPS6594(i2c);

    return tps6594_xfer_send(s, &s->i2c1, i2c->address + s->page, false,
                             data);
}

static uint8_t tps6594_recv(I2CSlave *i2c)
{
    TPS6594State *s = TPS6594(i2c);

    return tps6594_xfer_recv(s, &s->i2c1, i2c->address + s->page, false);
}

/*
 * The I2C2 interface: page 4 at its own address (I2C2_ID), while GPIO1/2
 * are its pins, the PMIC's digital core is powered and the 2 ms after
 * TRIGGER_I2C_2 are over.
 */
static bool tps6594_i2c2_match(I2CSlave *candidate, uint8_t address,
                               bool broadcast, I2CNodeList *current_devs)
{
    TPS6594I2c2State *d = TPS6594_I2C2(candidate);
    TPS6594State *s = d->pmic;

    if ((!broadcast && address != candidate->address) || !s ||
        !tps6594_i2c2_pins(s) || tps6594_lp_standby(s) ||
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) < s->i2c2_off_until) {
        return false;
    }
    I2CNode *node = g_new(struct I2CNode, 1);
    node->elt = candidate;
    QLIST_INSERT_HEAD(current_devs, node, next);
    return true;
}

static int tps6594_i2c2_event(I2CSlave *i2c, enum i2c_event event)
{
    tps6594_xfer_event(&TPS6594_I2C2(i2c)->x, event);
    return 0;
}

static int tps6594_i2c2_send(I2CSlave *i2c, uint8_t data)
{
    TPS6594I2c2State *d = TPS6594_I2C2(i2c);
    TPS6594State *s = d->pmic;
    uint8_t page = s->page;
    int r;

    s->page = 4;
    s->in_i2c2 = true;
    r = tps6594_xfer_send(s, &d->x, i2c->address, true, data);
    s->in_i2c2 = false;
    s->page = page;
    return r;
}

static uint8_t tps6594_i2c2_recv(I2CSlave *i2c)
{
    TPS6594I2c2State *d = TPS6594_I2C2(i2c);
    TPS6594State *s = d->pmic;
    uint8_t page = s->page;
    uint8_t v;

    s->page = 4;
    s->in_i2c2 = true;
    v = tps6594_xfer_recv(s, &d->x, i2c->address, true);
    s->in_i2c2 = false;
    s->page = page;
    return v;
}

static void tps6594_i2c2_reset_hold(Object *obj, ResetType type)
{
    memset(&TPS6594_I2C2(obj)->x, 0, sizeof(TPS6594I2cXfer));
}

/*
 * The I2C2 interface is the same device as I2C1 (SLVSEA7B 8.5: one
 * register file, page 4 reached over I2C2): "pmic" links it to the
 * tps6594 whose state it serves, one I2C2 per PMIC. Its "address" is the
 * NVM's I2C2_ID (8.6.1); the board puts it on the bus GPIO1/GPIO2 are
 * wired to.
 */
static void tps6594_i2c2_realize(DeviceState *dev, Error **errp)
{
    TPS6594I2c2State *d = TPS6594_I2C2(dev);

    if (!d->pmic) {
        error_setg(errp, "tps6594-i2c2: property 'pmic' (the tps6594 this "
                   "is the I2C2 interface of) is not set");
        return;
    }
    if (d->pmic->i2c2 && d->pmic->i2c2 != d) {
        error_setg(errp, "tps6594-i2c2: the tps6594 has an I2C2 interface "
                   "already");
        return;
    }
    d->pmic->i2c2 = d;
}

/* HW-VERIFY(board): the EVM wires PMIC-A's I2C2 (GPIO1 SCL_I2C2, GPIO2 SDA_I2C2) to the SoC's MCU_I2C0 and its address is I2C2_ID 12h; TI: SLVUCI2A Table 2-5 (I2C2 to MCU_I2C0) and Table 4-11 (I2C2_ID 12h) for TI's power design, the EVM's schematic is not held; check: on the EVM in U-Boot select the MCU_I2C0 bus (i2c bus lists it) and i2c probe: 12 is listed */
void tps6594_attach_i2c2(TPS6594State *s, I2CBus *bus, uint8_t addr)
{
    I2CSlave *i2c = i2c_slave_new(TYPE_TPS6594_I2C2, addr);

    object_property_set_link(OBJECT(i2c), "pmic", OBJECT(s), &error_abort);
    object_property_add_child(OBJECT(s), "i2c2", OBJECT(i2c));
    i2c_slave_realize_and_unref(i2c, bus, &error_fatal);
}

/*
 * Test and board hook: "raise-int" = (register << 8) | bits sets bits in
 * an interrupt leaf register of page 0, as the PMIC's own events would
 * (INT_FSM_ERR bits 7:4 are summaries: set their leaves instead), or
 * with 0x408 << 8 | bits in page 4's WD_ERR_STATUS.
 */
static void tps6594_set_raise_int(Object *obj, Visitor *v, const char *name,
                                  void *opaque, Error **errp)
{
    TPS6594State *s = TPS6594(obj);
    uint32_t value;
    uint8_t reg;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if ((value >> 8) == 0x400 + R_WD_ERR_STATUS) {
        /* 0x408xx: WD_ERR_STATUS, the data sheet's offset 408h (page 4) */
        s->regs[4][R_WD_ERR_STATUS] |= value & 0xff;
        tps6594_update_int(s);
        return;
    }
    reg = value >> 8;
    if (value > 0xffff || !(tps6594_is_int_leaf(reg) || reg == R_INT_GPIO)) {
        error_setg(errp, "tps6594: 0x%x is not an interrupt register", reg);
        return;
    }
    s->regs[0][reg] |= value & (reg == R_INT_GPIO ? 0x07 : 0xff);
    tps6594_update_int(s);
}

/*
 * NVM defaults of the EVM's PMIC-A, a TPS6594133A-Q1 (my reading: TI's
 * SLVUCI2A, March 2023 / May 2025, "Powering Jacinto J7 SoC Family For
 * Isolated Power Groups With TPS6594133A-Q1 PMIC and Dual HCPS
 * Converters", for J784S4/J721S2). Where SLVUCI2A says the TO_ACTIVE sequence
 * (5.3.8) changes a field, the value is the one after it: the model has
 * no PFSM and starts in ACTIVE, where the SoC first reads it. Field
 * positions from data sheet SLVSEA7B 8.7. Not set: PHASE_CONFIG
 * MP_CONFIG 0x2 (2+1+1+1, l.892), I2C1_ID 0x48 and I2C2_ID 0x12
 * (l.1496-1497), SS_MODE, SPREAD_SPECTRUM_2 and GENERAL_REG_x: no such
 * register or field in SLVSEA7B's register map.
 */
/* HW-VERIFY(board): the EVM's (and the SK-AM69's) PMIC-A is a TPS6594133A-Q1 with the NVM of SLVUCI2A tables 4-2 to 4-11, read after start-up as DEV_REV 82h, NVM_CODE_1 3Ah, NVM_CODE_2 05h, BUCK1/3/4/5_CTRL 21h, BUCK2_CTRL 20h, LDO1-4_CTRL 31h, GPIO1-11_CONF 20h 40h 50h D0h 01h 03h 30h 18h 48h 10h 43h, MISC_CTRL 1Bh, RTC_CTRL_2 E0h; TI: SLVUCI2A (TPS6594133A-Q1 with dual HCPS converters for J784S4/J721S2) gives these values; no document held says which orderable part and NVM revision TI's boards carry (the device tree says only ti,tps6594-q1), and the model's note calls it its reading; check: in U-Boot on the board i2c dev 0 then i2c md 0x48 0x00 0x100 and compare with the same dump on the model: bytes 01h-03h 82 3a 05 identify the NVM, every other difference names a register to correct */
static const struct {
    uint8_t reg, val;
} tps6594_nvm[] = {
    { 0x02, 0x3a },                     /* NVM_CODE_1 TI_NVM_ID, l.890 */
    { 0x03, 0x05 },                     /* NVM_CODE_2 TI_NVM_REV, l.891 */
    /*
     * BUCKn_CTRL (l.906-959): PLDN 1, RV_SEL 1, the rest 0; after
     * TO_ACTIVE EN 1 for BUCK1, 3, 4, 5 and RV_SEL 0 (l.899-900).
     */
    { 0x04, 0x21 }, { 0x06, 0x20 }, { 0x08, 0x21 },
    { 0x0a, 0x21 }, { 0x0c, 0x21 },
    /* BUCKn_CONF ILIM << 3 | SLEW_RATE (l.913-960) */
    { 0x05, 0x2c }, { 0x07, 0x2c }, { 0x09, 0x2c },     /* 5.5 A, 2.5 mV/us */
    { 0x0b, 0x2b },                                     /* 5.5 A, 5.0 mV/us */
    { 0x0d, 0x1c },                                     /* 3.5 A, 2.5 mV/us */
    /*
     * BUCKn_VOUT_1/2, LDOn_VOUT (l.961-970, 1025-1031); the same as the
     * pmic@48 regulator constraints of TI's Linux 6.12.57
     * k3-j784s4-j742s2-evm-common.dtsi.
     */
    { 0x0e, 0x73 }, { 0x0f, 0x73 },     /* BUCK1 1.10 V (buck12 vdd_ddr_1v1) */
    { 0x10, 0x73 }, { 0x11, 0x73 },     /* BUCK2 1.10 V (buck12 phase 2) */
    { 0x12, 0x41 }, { 0x13, 0x41 },     /* BUCK3 0.85 V vdd_ram_0v85 */
    { 0x14, 0xb2 }, { 0x15, 0xb2 },     /* BUCK4 1.80 V vdd_io_1v8 */
    { 0x16, 0x41 }, { 0x17, 0x41 },     /* BUCK5 0.85 V vdd_mcu_0v85 */
    /* BUCKn_PG_WINDOW UV_THR << 3 | OV_THR, 3 and 3 (l.971-980) */
    { 0x18, 0x1b }, { 0x19, 0x1b }, { 0x1a, 0x1b }, { 0x1b, 0x1b },
    { 0x1c, 0x1b },
    /*
     * LDOn_CTRL (l.1001-1024): PLDN 1 (125 Ohm), RV_SEL 1; after
     * TO_ACTIVE EN 1, VMON_EN 1, RV_SEL 0 for all four (l.994-995).
     */
    { 0x1d, 0x31 }, { 0x1e, 0x31 }, { 0x1f, 0x31 }, { 0x20, 0x31 },
    { 0x23, 0x1c << 1 },                /* LDO1 1.80 V vdd_mcuio_1v8 */
    { 0x24, 0x3a << 1 },                /* LDO2 3.30 V, linear (l.1027) */
    { 0x25, 0x08 << 1 },                /* LDO3 0.80 V vds_dll_0v8 */
    { 0x26, 0x38 },                     /* LDO4 1.80 V vda_mcu_1v8 */
    /* LDOn_PG_WINDOW (l.1032-1051): 5 %, LDO2 10 % */
    { 0x27, 0x1b }, { 0x28, 0x3f }, { 0x29, 0x1b }, { 0x2a, 0x1b },
    /*
     * VCCA (l.1055-1067): VMON_EN set when VCCA comes up; PG_SET 1 (5 V,
     * the NVM's; the PMIC picks 3.3 or 5 V from the sensed VCCA, not
     * known for the EVM), UV/OV 10 %.
     */
    { 0x2b, 0x01 }, { 0x2c, 0x7f },
    /*
     * GPIOn_CONF SEL << 5 | DEGLITCH_EN << 4 | PU_PD_EN << 3 | PU_SEL << 2
     * | OD << 1 | DIR (l.1082-1172).
     */
    { 0x31, 0x20 },                     /* GPIO1 SCL_I2C2 */
    { 0x32, 0x40 },                     /* GPIO2 SDA_I2C2 */
    { 0x33, 0x50 },                     /* GPIO3 NERR_SOC, deglitch */
    { 0x34, 0xd0 },                     /* GPIO4 LP_WKUP1, deglitch */
    { 0x35, 0x01 },                     /* GPIO5 output, push-pull */
    { 0x36, 0x03 },                     /* GPIO6 output, open drain */
    { 0x37, 0x30 },                     /* GPIO7 NERR_MCU, deglitch */
    { 0x38, 0x18 },                     /* GPIO8 input, pull-down, deglitch */
    { 0x39, 0x48 },                     /* GPIO9 DISABLE_WDOG, pull-down */
    { 0x3a, 0x10 },                     /* GPIO10 input, deglitch */
    { 0x3b, 0x43 },                     /* GPIO11 NRSTOUT_SOC, open drain */
    { 0x3c, 0x01 },                     /* NPWRON_CONF ENABLE, NRSTOUT_OD */
    /* Table 4-10 (l.1415-1475) */
    { 0x7d, 0x00 },                     /* CONFIG_1: NSLEEPn_MASK 0 */
    { 0x84, 0x0f },                     /* RECOV_CNT_REG_2 RECOV_CNT_THR */
    { 0x8a, 0x1f },                     /* FREQ_SEL: all bucks 4.4 MHz */
    { 0x8b, 0x0b },                     /* FSM_STEP_SIZE PFSM_DELAY_STEP */
    { 0x8c, 0xff }, { 0x8d, 0xff },     /* LDO_RV_TIMEOUT 16 ms (l.1458) */
    { 0xc3, 0x60 },                     /* RTC_CTRL_2 STARTUP_DEST ACTIVE */
    { 0xcd, 0x2d }, { 0xce, 0x9d },     /* PFSM_DELAY_REG_1/2 */
    /*
     * Table 4-7 (l.1198-1212) rail groups and FSM triggers; Table 4-8
     * (l.1229-1340) FSM trigger and interrupt masks.
     */
    { 0x41, 0xa5 },     /* RAIL_SEL_1: BUCK1/2 MCU, BUCK3/4 SOC */
    { 0x42, 0x95 },     /* RAIL_SEL_2: BUCK5, LDO1, LDO2 MCU, LDO3 SOC */
    { 0x43, 0x05 },     /* RAIL_SEL_3: LDO4 MCU, VCCA MCU */
    { 0x44, 0x1a },     /* FSM_TRIG_SEL_1: MCU, SOC MCU power error; OTHER
                         * orderly; SEVERE immediate */
    { 0x45, 0x01 },     /* FSM_TRIG_SEL_2: MODERATE orderly */
    { 0x46, 0x55 }, { 0x47, 0x55 },     /* FSM_TRIG_MASK_1/2: masked, low */
    { 0x48, 0x1d },     /* FSM_TRIG_MASK_3: GPIO10 masked high */
    { 0x4f, 0xff }, { 0x50, 0xff },     /* GPIO1-8 edge interrupts off */
    { 0x51, 0x3d },     /* MASK_GPIO9_11: only GPIO10_FALL generated */
    { 0x52, 0x11 },     /* MASK_STARTUP: NPWRON_START, FSD masked */
    { 0x53, 0x02 },     /* MASK_MISC: EXT_CLK masked */
    { 0x54, 0x30 },     /* MASK_MODERATE_ERR: SPMI_ERR, NPWRON_LONG */
    /*
     * After TO_ACTIVE (SLVUCI2A 5.3.8): AMUXOUT_EN, CLKMON_EN, NRSTOUT,
     * NRSTOUT_SOC set, LPM_EN 0; FORCE_EN_DRV_LOW cleared at its end; the
     * PFSM sets FIRST_STARTUP_DONE on entering the mission states (5.1).
     */
    { 0x81, 0x1b }, { 0x82, 0x00 }, { 0xc3, 0xe0 },
};

/*
 * Property "nvm": REG=VAL pairs (page 0, comma-separated) another NVM
 * configuration than the EVM's TPS6594133A has, over tps6594_nvm[]: a
 * board whose PMIC is another orderable (the Toradex Aquila AM69 V1.1's
 * BUCK5 3.3 V and LDO2 2.5 V, hw/arm/j784s4-aquila-am69.c). The pairs
 * are register reset values only: the sequences stay tps6594_nvm[]'s.
 */
static void tps6594_nvm_extra(TPS6594State *s, bool vout_only)
{
    g_auto(GStrv) pairs = NULL;

    if (!s->nvm || !*s->nvm) {
        return;
    }
    pairs = g_strsplit(s->nvm, ",", -1);
    for (int i = 0; pairs[i]; i++) {
        g_auto(GStrv) kv = g_strsplit(pairs[i], "=", 2);
        unsigned int reg, val;

        if (g_strv_length(kv) != 2 || qemu_strtoui(kv[0], NULL, 0, &reg) ||
            qemu_strtoui(kv[1], NULL, 0, &val) || reg > 0xff || val > 0xff) {
            error_report("tps6594: nvm=%s: '%s' is not REG=VAL (0..0xff)",
                         s->nvm, pairs[i]);
            exit(1);
        }
        if (vout_only &&
            !((reg >= 0x0e && reg <= 0x17) || (reg >= 0x23 && reg <= 0x26))) {
            continue;
        }
        s->regs[0][reg] = val;
    }
}

static void tps6594_restore_vout(TPS6594State *s)
{
    for (int i = 0; i < ARRAY_SIZE(tps6594_nvm); i++) {
        uint8_t reg = tps6594_nvm[i].reg;

        if ((reg >= 0x0e && reg <= 0x17) || (reg >= 0x23 && reg <= 0x26)) {
            s->regs[0][reg] = tps6594_nvm[i].val;
        }
    }
    tps6594_nvm_extra(s, true);
}

/*
 * The INIT state's register load (8.4.1.1.1, 8.4.1.7): power_on (POR,
 * QEMU's start) clears everything; otherwise the RTC domain keeps its bits
 * (tps6594_rtc_domain[], 0xb5-0xd0) and RECOV_CNT (the recovery counter
 * has to live through SAFE_RECOVERY -> INIT to count; not in the data
 * sheet's list: my reading). Everything else: SLVSEA7B 8.7 reset values,
 * the NVM's on top (tps6594_nvm[]).
 */
/* HW-VERIFY(board): PMIC-A's recovery counter RECOV_CNT (RECOV_CNT_REG_1, 83h, bits 3:0) survives the INIT state's register reload on the way out of SAFE_RECOVERY, though it is not among the bits the data sheet lists as kept; TI: data sheet SLVSEA7B 8.4.1.1.1 and 8.4.1.7 list the RTC-domain bits without RECOV_CNT, while 8.4.1.3 has the counter count recoveries up to RECOV_CNT_THR; check: no direct check without forcing a PMIC fault on a bench (an over- or undervoltage on a rail of the MCU group makes the PMIC go through SAFE_RECOVERY and INIT; i2c md 0x48 0x83 1 then reads 01 if the model is right); closest without a fault: after a PMIC watchdog warm reset the same read shows 01, which covers the warm path only */
static void tps6594_load_defaults(TPS6594State *s, bool power_on)
{
    uint8_t *p0 = s->regs[0], *p4 = s->regs[4];
    uint8_t kept[TPS6594_PAGES][256];

    memcpy(kept, s->regs, sizeof(kept));
    memset(s->regs, 0, sizeof(s->regs));
    for (int i = 0; i < 256; i++) {
        p0[i] = tps6594_regs_p0[i].reset;
        p4[i] = tps6594_regs_p4[i].reset;
    }
    p0[R_DEV_REV] = s->dev_rev;
    for (int i = 0; i < ARRAY_SIZE(tps6594_nvm); i++) {
        p0[tps6594_nvm[i].reg] = tps6594_nvm[i].val;
    }
    tps6594_nvm_extra(s, false);
    if (power_on) {
        /*
         * RTC frozen at reset (RTC_CTRL_1 0), its calendar registers 0.
         * With rtc-running (not the data sheet's) STOP_RTC is 1 and the
         * calendar is QEMU's RTC time (-rtc base=), offset 0.
         */
        s->rtc_offset = 0;
        s->rtc_wday_offset = 0;
        if (s->rtc_running) {
            p0[R_RTC_CTRL_1] = RTC_CTRL_1_STOP_RTC;
            tps6594_rtc_start_qemu(s);
        }
        memset(s->rtc_shadow, 0, sizeof(s->rtc_shadow));
        s->wd_qst_cnt = 0;
        s->wd_lfsr = 0;
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(tps6594_rtc_domain); i++) {
        uint8_t pg = tps6594_rtc_domain[i].page;
        uint8_t reg = tps6594_rtc_domain[i].reg;
        uint8_t m = tps6594_rtc_domain[i].mask;

        s->regs[pg][reg] = (s->regs[pg][reg] & ~m) | (kept[pg][reg] & m);
    }
    memcpy(&p0[R_RTC_DOMAIN_FIRST], &kept[0][R_RTC_DOMAIN_FIRST],
           R_RTC_DOMAIN_LAST - R_RTC_DOMAIN_FIRST + 1);
    p0[R_RECOV_CNT_REG_1] = kept[0][R_RECOV_CNT_REG_1] & 0x0f;
}

static void tps6594_reset_hold(Object *obj, ResetType type)
{
    TPS6594State *s = TPS6594(obj);
    bool stuck = s->fsm_state == TPS6594_FSM_SAFE_RECOVERY && s->safe_stuck;
    bool power_on = !s->powered;

    s->page = 0;
    memset(&s->i2c1, 0, sizeof(s->i2c1));
    /*
     * A machine reset the board asked for from a reset pin of the PMIC
     * (keep_next_reset), or one while the PMIC holds nRSTOUT or nRSTOUT_SOC
     * low, is the PMIC's own (its sequence, the board's wiring): the PMIC
     * is not reset by it, as on a board. Any other machine reset in SAFE
     * RECOVERY above RECOV_CNT_THR is the power cycle that ends it
     * (8.4.1.3.1: "until VCCA voltage is below the VCCA_UVLO threshold and
     * the device is power cycled"): a power-on reset.
     */
    /* HW-VERIFY(pmic): the power cycle that ends a SAFE_RECOVERY above RECOV_CNT_THR is a power-on reset of PMIC-A (RTC domain and RECOV_CNT cleared too, VCCA and the RTC LDO both lost); TI: SLVSEA7B 8.4.1.3.1 "until VCCA voltage is below the VCCA_UVLO threshold and the device is power cycled", silent on whether the RTC domain survives that on the EVM (its supply wiring is not in a document held); check: on the EVM set SCRATCH_PAD_REG_1 (0x48:0xc9) = 5Ah, force the stuck SAFE (RECOV_CNT_THR 1, two ESM_MCU errors), switch the board's supply off and on, read 0xc9 (00h: power-on reset as modelled) and RECOV_CNT 0x83 */
    s->kept_reset = !power_on &&
        (s->keep_next_reset ||
         ((~s->regs[0][R_MISC_CTRL] & (MISC_NRSTOUT | MISC_NRSTOUT_SOC)) &&
          !stuck));
    s->keep_next_reset = false;
    if (!s->kept_reset && stuck) {
        power_on = true;
    }
    if (s->kept_reset) {
        return;
    }
    for (int x = 0; x < 2; x++) {
        timer_del(s->esm_timer[x]);
        timer_del(s->esm_pwm_timer[x]);
        s->esm_stage[x] = 0;
        s->esm_edge_ns[x] = -1;
        s->esm_prev_good[x] = false;
    }
    timer_del(s->nrst_timer);
    timer_del(s->wd_timer);
    timer_del(s->fsm_timer);
    timer_del(s->rtc_timer);
    timer_del(s->seq_timer);
    timer_del(s->npwron_timer);
    s->nrst_low = 0;
    s->wd_state = TPS6594_WD_OFF;
    s->faults = 0;
    s->fsm_state = TPS6594_FSM_ACTIVE;
    s->fsm_severe = false;
    s->seq = TPS6594_SEQ_NONE;
    s->safe_stuck = false;
    s->i2c0_req = false;
    s->npwron_on = s->npwron_off = false;
    s->lp_wake = 0;
    tps6594_load_defaults(s, power_on);
    /*
     * INIT and TO_ACTIVE (STARTUP_DEST ACTIVE) are done when software
     * starts: the registers as TO_ACTIVE leaves them (tps6594_nvm[]),
     * GPIO9 EN_3V3_VIO high; the start-up interrupts pending.
     */
    tps6594_init_regs(s);
    s->regs[0][R_GPIO_OUT_2] |= 0x01;
    s->nsleep = s->regs[0][R_FSM_NSLEEP_TRIGGERS] & 3;
    s->powered = true;
}

static void tps6594_reset_exit(Object *obj, ResetType type)
{
    TPS6594State *s = TPS6594(obj);

    if (s->kept_reset) {
        s->kept_reset = false;
        return;
    }
    tps6594_update_int(s);
    /* the outputs at their levels; nRSTOUT and nRSTOUT_SOC released */
    s->pin_level = ~tps6594_pin_levels(s);
    tps6594_update_pins_edges(s, false);
    s->nsleep = tps6594_nsleep_now(s);
    s->pwr_out = 0xff;
    tps6594_update_pwr(s);
    tps6594_wd_start(s);
    tps6594_rtc_arm(s);
}

void tps6594_keep_over_next_reset(TPS6594State *s)
{
    s->keep_next_reset = true;
}

/* Board access (the sleep area, j784s4-evm.c): as over I2C, no bus. */
void tps6594_reg_write(TPS6594State *s, uint8_t page, uint8_t reg,
                       uint8_t val)
{
    uint8_t cur = s->page;

    s->page = page;
    tps6594_write_reg(s, reg, val);
    s->page = cur;
}

uint8_t tps6594_reg_read(TPS6594State *s, uint8_t page, uint8_t reg)
{
    uint8_t cur = s->page;
    uint8_t v;

    if (page >= TPS6594_PAGES) {
        return 0;
    }
    s->page = page;
    v = tps6594_read_reg(s, reg);
    s->page = cur;
    return v;
}

uint8_t tps6594_pfsm_state(TPS6594State *s)
{
    return s->fsm_state;
}

static void tps6594_wd_timer_cb(void *opaque)
{
    tps6594_wd_timer(opaque);
}

static void tps6594_init(Object *obj)
{
    TPS6594State *s = TPS6594(obj);

    qdev_init_gpio_out_named(DEVICE(obj), &s->nint, "nint", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tps6594_set_nerr_mcu, "nerr-mcu", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tps6594_set_nerr_soc, "nerr-soc", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->nrstout, "nrstout", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->nrstout_soc, "nrstout-soc", 1);
    qdev_init_gpio_out_named(DEVICE(obj), s->gpio_out, "gpio-out", 11);
    qdev_init_gpio_in_named(DEVICE(obj), tps6594_set_pin, "gpio", 11);
    qdev_init_gpio_in_named(DEVICE(obj), tps6594_set_enable, "enable", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->power_off, "power-off", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->mcu_pwr, "mcu-pwr", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->soc_pwr, "soc-pwr", 1);
    s->nrst_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6594_nrst_release, s);
    s->esm_pin[0] = s->esm_pin[1] = true;
    s->esm_timer[0] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                   tps6594_esm_timer_mcu, s);
    s->esm_timer[1] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                   tps6594_esm_timer_soc, s);
    s->esm_pwm_timer[0] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                       tps6594_esm_pwm_timer_mcu, s);
    s->esm_pwm_timer[1] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                       tps6594_esm_pwm_timer_soc, s);
    s->wd_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6594_wd_timer_cb, s);
    s->fsm_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6594_fsm_timer, s);
    s->seq_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6594_seq_timer, s);
    s->npwron_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps6594_npwron_timer,
                                   s);
    s->rtc_timer = timer_new_ns(rtc_clock, tps6594_rtc_tick, s);
    object_property_add(obj, "raise-int", "uint32", NULL, NULL,
                        tps6594_set_raise_int, NULL, NULL);
    object_property_add_str(obj, "fault", tps6594_get_fault_prop,
                            tps6594_set_fault_prop);
    object_property_add_str(obj, "fsm-state", tps6594_get_state_prop, NULL);
}

static bool tps6594_behaviour_needed(void *opaque)
{
    return true;
}

/*
 * Version 2: the timed power sequences, the Table 5-1
 * latches, nPWRON and LP_STANDBY wake state, the RTC's AUTO_COMP and
 * ROUND_30S, the I2C1 CRC transfer and I2C2's 2 ms off after
 * TRIGGER_I2C_2. Not migrated: keep_next_reset and kept_reset (only
 * between a reset request and its processing), eval_busy/eval_again,
 * pins_busy, in_i2c2 (within one bus access).
 */
static const VMStateDescription vmstate_tps6594_behaviour = {
    .name = TYPE_TPS6594 "/behaviour",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = tps6594_behaviour_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(wd_state, TPS6594State),
        VMSTATE_UINT8(wd_qst_cnt, TPS6594State),
        VMSTATE_UINT8(wd_lfsr, TPS6594State),
        VMSTATE_UINT8(wd_sync_writes, TPS6594State),
        VMSTATE_UINT8(wd_answers, TPS6594State),
        VMSTATE_BOOL(wd_seq_bad, TPS6594State),
        VMSTATE_BOOL(wd_seq_done, TPS6594State),
        VMSTATE_BOOL(wd_seq_late, TPS6594State),
        VMSTATE_INT64(wd_start_ns, TPS6594State),
        VMSTATE_TIMER_PTR(wd_timer, TPS6594State),
        VMSTATE_UINT8(fsm_state, TPS6594State),
        VMSTATE_UINT8(nsleep, TPS6594State),
        VMSTATE_TIMER_PTR(fsm_timer, TPS6594State),
        VMSTATE_BOOL(fsm_severe, TPS6594State),
        VMSTATE_UINT64(faults, TPS6594State),
        VMSTATE_UINT16(pin_driven, TPS6594State),
        VMSTATE_UINT16(pin_ext, TPS6594State),
        VMSTATE_UINT16(pin_level, TPS6594State),
        VMSTATE_INT64_ARRAY(esm_edge_ns, TPS6594State, 2),
        VMSTATE_BOOL_ARRAY(esm_prev_good, TPS6594State, 2),
        VMSTATE_TIMER_PTR_ARRAY(esm_pwm_timer, TPS6594State, 2),
        VMSTATE_TIMER_PTR(rtc_timer, TPS6594State),
        VMSTATE_INT64_V(rtc_comp_next, TPS6594State, 2),
        VMSTATE_INT64_V(rtc_round_at, TPS6594State, 2),
        VMSTATE_INT64_V(rtc_round_to, TPS6594State, 2),
        VMSTATE_UINT8_V(seq, TPS6594State, 2),
        VMSTATE_UINT8_V(seq_step, TPS6594State, 2),
        VMSTATE_INT64_V(seq_t0, TPS6594State, 2),
        VMSTATE_TIMER_PTR_V(seq_timer, TPS6594State, 2),
        VMSTATE_BOOL_V(safe_stuck, TPS6594State, 2),
        VMSTATE_BOOL_V(i2c0_req, TPS6594State, 2),
        VMSTATE_BOOL_V(npwron_on, TPS6594State, 2),
        VMSTATE_BOOL_V(npwron_off, TPS6594State, 2),
        VMSTATE_TIMER_PTR_V(npwron_timer, TPS6594State, 2),
        VMSTATE_INT64_V(npwron_t0, TPS6594State, 2),
        VMSTATE_UINT8_V(lp_wake, TPS6594State, 2),
        VMSTATE_UINT8_V(pwr_out, TPS6594State, 2),
        VMSTATE_UINT8_V(i2c1.crc_n, TPS6594State, 2),
        VMSTATE_UINT8_V(i2c1.crc_data, TPS6594State, 2),
        VMSTATE_INT64_V(i2c2_off_until, TPS6594State, 2),
        VMSTATE_END_OF_LIST()
    }
};

/* Version 5: rtc_offset counts ns (before: seconds). */
static int tps6594_post_load(void *opaque, int version_id)
{
    TPS6594State *s = opaque;

    if (version_id < 5) {
        s->rtc_offset *= RTC_NS;
        s->rtc_round_at = 0;
        if (s->regs[0][R_RTC_CTRL_1] & RTC_CTRL_1_STOP_RTC) {
            tps6594_rtc_comp_rearm(s, tps6594_rtc_ns(s));
        }
    }
    return 0;
}

static const VMStateDescription vmstate_tps6594 = {
    .name = TYPE_TPS6594,
    .version_id = 5,
    .minimum_version_id = 1,
    .post_load = tps6594_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TPS6594State),
        VMSTATE_UINT8_2DARRAY(regs, TPS6594State, TPS6594_PAGES, 256),
        VMSTATE_UINT8(page, TPS6594State),
        VMSTATE_UINT8(i2c1.ptr, TPS6594State),
        VMSTATE_BOOL(i2c1.have_ptr, TPS6594State),
        VMSTATE_INT64_V(rtc_offset, TPS6594State, 2),
        VMSTATE_UINT8_V(rtc_wday_offset, TPS6594State, 2),
        VMSTATE_UINT8_ARRAY_V(rtc_shadow, TPS6594State, 7, 2),
        VMSTATE_BOOL_ARRAY_V(esm_pin, TPS6594State, 2, 3),
        VMSTATE_UINT8_ARRAY_V(esm_stage, TPS6594State, 2, 3),
        VMSTATE_ARRAY_OF_POINTER(esm_timer, TPS6594State, 2, 3,
                                 vmstate_info_timer, QEMUTimer),
        VMSTATE_UINT8_V(nrst_low, TPS6594State, 4),
        VMSTATE_TIMER_PTR_V(nrst_timer, TPS6594State, 4),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_tps6594_behaviour,
        NULL
    }
};

/*
 * DEV_REV is NVM-defined (data sheet SLVSEA7 8.7.1.1: "refer to the user's
 * guide"). 0x82: TI SLVUCI2A Table 4-2 "Device Identification NVM
 * Settings", DEV_REV DEVICE_ID 0x82 (TPS6594133A-Q1 for the J784S4;
 * slvuci2.txt l.889; not read from an EVM); not 0x08, the revision-1
 * value Linux's tps6594-esm refuses.
 */
static const Property tps6594_properties[] = {
    DEFINE_PROP_UINT8("dev-rev", TPS6594State, dev_rev, 0x82),
    /*
     * Off (the data sheet): the RTC resets frozen at 0, as on an EVM whose
     * RTC lost power. On: it runs from reset at QEMU's RTC time, so a
     * guest reads the -rtc base= wall clock at boot without a set_time.
     */
    DEFINE_PROP_BOOL("rtc-running", TPS6594State, rtc_running, false),
    /*
     * The board's level on the DISABLE_WDOG pin (GPIO9 in the EVM NVM)
     * when nRSTOUT is released: on (high) keeps the watchdog in its Long
     * Window (WD_PWRHOLD, 8.3.11.4). Chosen for the EVM: TI's SLVUCI2A
     * (l.721) says the watchdog is disabled by default on the
     * TPS6594133A while its NVM sets WD_EN (Table 4-12); the EVM's strap
     * is not in the documents held (searched downloads/, SLVUCI2A, TI's
     * EVM device trees), so on, else a 772 s Long Window would warm-reset
     * a guest that does not serve the watchdog (none of TI's do).
     */
    /* HW-VERIFY(board): on the EVM PMIC-A's DISABLE_WDOG pin (GPIO9) is high when nRSTOUT is released, so the watchdog stays in its Long Window and never resets software that does not serve it; TI: SLVUCI2A 3 (text l.721) says the watchdog is disabled by default on the TPS6594133A while its NVM sets WD_EN (Table 4-12); the EVM's strap on GPIO9 is in no document held; check: in U-Boot on the EVM i2c dev 0 then i2c md 0x48 0x39 1 (GPIO9_CONF, 48h selects DISABLE_WDOG), i2c md 0x48 0x40 1 (GPIO_IN_2 bit 0 is GPIO9's level: 1 if the model is right) and i2c md 0x4c 0x09 1 (WD_THR_CFG bit 6 WD_EN); an EVM left at the U-Boot prompt for 15 minutes (the Long Window is 772 s) without a reset agrees */
    DEFINE_PROP_BOOL("wdog-disable-pin", TPS6594State, wdog_disable_pin,
                     true),
    /* REG=VAL[,REG=VAL...]: NVM reset values over the EVM part's */
    DEFINE_PROP_STRING("nvm", TPS6594State, nvm),
};

static void tps6594_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = tps6594_event;
    k->send = tps6594_send;
    k->recv = tps6594_recv;
    k->match_and_add = tps6594_match;
    rc->phases.hold = tps6594_reset_hold;
    rc->phases.exit = tps6594_reset_exit;
    device_class_set_props(dc, tps6594_properties);
    dc->vmsd = &vmstate_tps6594;
    dc->desc = "TI TPS6594-Q1 PMIC (register interface)";
}

static const VMStateDescription vmstate_tps6594_i2c2 = {
    .name = TYPE_TPS6594_I2C2,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TPS6594I2c2State),
        VMSTATE_UINT8(x.ptr, TPS6594I2c2State),
        VMSTATE_BOOL(x.have_ptr, TPS6594I2c2State),
        VMSTATE_UINT8(x.crc_n, TPS6594I2c2State),
        VMSTATE_UINT8(x.crc_data, TPS6594I2c2State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property tps6594_i2c2_properties[] = {
    DEFINE_PROP_LINK("pmic", TPS6594I2c2State, pmic, TYPE_TPS6594,
                     TPS6594State *),
};

static void tps6594_i2c2_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = tps6594_i2c2_event;
    k->send = tps6594_i2c2_send;
    k->recv = tps6594_i2c2_recv;
    k->match_and_add = tps6594_i2c2_match;
    rc->phases.hold = tps6594_i2c2_reset_hold;
    dc->realize = tps6594_i2c2_realize;
    device_class_set_props(dc, tps6594_i2c2_properties);
    dc->vmsd = &vmstate_tps6594_i2c2;
    dc->desc = "TI TPS6594-Q1 PMIC, its I2C2 interface (watchdog page)";
}

static const TypeInfo tps6594_types[] = {
    {
        .name = TYPE_TPS6594,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TPS6594State),
        .instance_init = tps6594_init,
        .class_init = tps6594_class_init,
    },
    {
        .name = TYPE_TPS6594_I2C2,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TPS6594I2c2State),
        .class_init = tps6594_i2c2_class_init,
    },
};

DEFINE_TYPES(tps6594_types)
