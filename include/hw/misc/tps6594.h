/*
 * TI TPS6594-Q1 power management IC, I2C register interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TPS6594_H
#define HW_MISC_TPS6594_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_TPS6594 "tps6594"
OBJECT_DECLARE_SIMPLE_TYPE(TPS6594State, TPS6594)
/* The I2C2 interface (page 4 at I2C2_ID), a second target of the device */
#define TYPE_TPS6594_I2C2 "tps6594-i2c2"
OBJECT_DECLARE_SIMPLE_TYPE(TPS6594I2c2State, TPS6594_I2C2)

/* One I2C interface's transfer: register pointer and the CRC protocol */
typedef struct TPS6594I2cXfer {
    uint8_t ptr;        /* register pointer */
    bool have_ptr;      /* the first written byte of this transfer was seen */
    uint8_t crc_n;      /* data bytes of this CRC transfer so far */
    uint8_t crc_data;   /* the data byte of a CRC write or read */
} TPS6594I2cXfer;

/* Register pages 0-4: 0-3 at I2C1 address + page, 4 on I2C2 (or + 4). */
#define TPS6594_PAGES 5

enum { TPS6594_WD_OFF, TPS6594_WD_LONGWIN, TPS6594_WD_WIN1, TPS6594_WD_WIN2 };
enum {
    TPS6594_FSM_ACTIVE, TPS6594_FSM_MCU_ONLY, TPS6594_FSM_RETENTION,
    TPS6594_FSM_PWR_SOC_ERR, TPS6594_FSM_STANDBY, TPS6594_FSM_LP_STANDBY,
    TPS6594_FSM_SAFE_RECOVERY,
};

struct TPS6594State {
    I2CSlave parent_obj;

    uint8_t regs[TPS6594_PAGES][256];
    uint8_t page;       /* page of the current transfer */
    TPS6594I2cXfer i2c1;  /* the I2C1 interface's transfer */

    /*
     * RTC: while running (RTC_CTRL_1 STOP_RTC = 1) the time is QEMU's RTC
     * time (-rtc base/clock) + rtc_offset seconds, the weekday + rtc_wday_offset
     * days; while frozen it is held in the RTC_SECONDS..RTC_WEEKS registers.
     */
    int64_t rtc_offset;     /* ns: calendar time = rtc_clock + rtc_offset */
    uint8_t rtc_wday_offset;
    int64_t rtc_comp_next;  /* calendar ns of the next hh:00:01 (AUTO_COMP) */
    int64_t rtc_round_at;   /* ROUND_30S: calendar ns it applies at, or 0 */
    int64_t rtc_round_to;   /* ... and the calendar seconds it sets */
    uint8_t rtc_shadow[7];  /* GET_TIME latch, read with RTC_V_OPT = 1 */

    /* ESM_MCU [0] and ESM_SoC [1]: input pin level, stage, delay timer */
    bool esm_pin[2];
    uint8_t esm_stage[2];   /* 0 monitoring, 1 delay-1, 2 delay-2 */
    QEMUTimer *esm_timer[2];

    /* nRSTOUT, nRSTOUT_SOC: low (bits NRST_*) for a pulse after ESM_x_RST */
    qemu_irq nrstout;
    qemu_irq nrstout_soc;
    uint8_t nrst_low;
    QEMUTimer *nrst_timer;
    bool unimp_logged[2][256]; /* pages 0, 4: -d unimp once (not migrated) */
    bool powered;       /* reset once (power-on): later resets keep LDOVRTC */

    /* Watchdog (page 4), data sheet 8.3.11 */
    uint8_t wd_state;       /* TPS6594_WD_* */
    uint8_t wd_qst_cnt;     /* question counter QST_CNT[3:0] */
    uint8_t wd_lfsr;        /* Markov chain x1 (bit 0) .. x4 (bit 3) */
    uint8_t wd_sync_writes; /* WD_ANSWER writes in the Long Window */
    uint8_t wd_answers;     /* answer bytes received in this sequence */
    bool wd_seq_bad;        /* bad event seen in this sequence */
    bool wd_seq_done;       /* trigger seen / Answer-0 received */
    bool wd_seq_late;       /* Window-1 ended before Answer-1 */
    int64_t wd_start_ns;    /* start of the Long Window */
    QEMUTimer *wd_timer;

    /* PFSM / FSM, data sheet 8.4.1 and SLVUCI2A 5 */
    uint8_t fsm_state;      /* TPS6594_FSM_* */
    bool keep_next_reset;   /* tps6594_keep_over_next_reset(), not migrated */
    uint8_t nsleep;         /* bit 0 NSLEEP1, bit 1 NSLEEP2 as last evaluated */
    QEMUTimer *fsm_timer;   /* SAFE_RECOVERY -> INIT */
    bool fsm_severe;        /* SAFE entered by an immediate shutdown */
    bool kept_reset;        /* this machine reset was the PMIC's own */
    uint64_t faults;        /* active fault conditions (tps6594_faults[]) */

    /*
     * The running power sequence (SLVUCI2A 5.3, Figures 5-2 to 5-13):
     * seq (TPS6594_SEQ_*, 0 none) and its next step, started at seq_t0;
     * fsm_state is its destination from its start.
     */
    uint8_t seq;
    uint8_t seq_step;
    int64_t seq_t0;
    QEMUTimer *seq_timer;
    bool safe_stuck;        /* SAFE_RECOVERY above RECOV_CNT_THR */
    bool i2c0_req;          /* TRIGGER_I2C_0 written, not yet taken */
    bool npwron_on;         /* nPWRON short press latched (ON request) */
    bool npwron_off;        /* nPWRON long press (OFF request) */
    QEMUTimer *npwron_timer;/* nPWRON debounce (50 ms) and long press (8 s) */
    int64_t npwron_t0;      /* the press's falling edge */
    bool eval_busy;         /* in tps6594_fsm_eval (not migrated) */
    bool eval_again;        /* ... and asked again from inside (not migrated) */
    uint8_t pwr_out;        /* last mcu-pwr | soc-pwr << 1 */
    uint8_t lp_wake;        /* LP_STANDBY wake: 1 + GPIO, 0x80 RTC, 0x40 pin */
    int64_t i2c2_off_until; /* I2C2 off 2 ms after TRIGGER_I2C_2 (ns) */
    bool in_i2c2;           /* an access over I2C2 runs (not migrated) */
    TPS6594I2c2State *i2c2; /* the I2C2 interface (page 4 at I2C2_ID) */

    /* GPIO1-11 (bits 0-10) and the ENABLE/NPWRON pin (bit 11) */
    uint16_t pin_driven;    /* an external level is applied */
    uint16_t pin_ext;       /* that level */
    uint16_t pin_level;     /* last computed pin levels (edge detection) */
    bool pins_busy;         /* in tps6594_update_pins (not migrated) */
    qemu_irq gpio_out[11];
    qemu_irq mcu_pwr, soc_pwr; /* high: the MCU / SoC rail group on */
    qemu_irq power_off;     /* high: every rail off (STANDBY, LP_STANDBY, SAFE) */

    /* ESM PWM mode, data sheet 8.3.12.1.2 */
    int64_t esm_edge_ns[2];
    bool esm_prev_good[2];
    QEMUTimer *esm_pwm_timer[2];

    /* RTC alarm and timer interrupts, data sheet 8.3.10.4 */
    QEMUTimer *rtc_timer;

    char *nvm;              /* property: NVM values over tps6594_nvm[] */
    bool wdog_disable_pin;  /* property: DISABLE_WDOG pin level at start */
    qemu_irq nint;      /* nINT, active low; not wired on the EVM model */
    uint8_t dev_rev;    /* property: DEV_REV (TI_DEVICE_ID) reset value */
    bool rtc_running;   /* property: the RTC runs at reset, at QEMU's time */
};

struct TPS6594I2c2State {
    I2CSlave parent_obj;

    TPS6594State *pmic;
    TPS6594I2cXfer x;
};

/* The FSM's state, TPS6594_FSM_* (board code). */
uint8_t tps6594_pfsm_state(TPS6594State *s);
/*
 * The next machine reset is the SoC's power-on at a wake from a low-power
 * state (the board's sleep code): the PMIC, powered all along, is not
 * reset by it (once).
 */
void tps6594_keep_over_next_reset(TPS6594State *s);
/*
 * Run the rest of the PFSM's power sequence at once (board code, for a
 * machine that is suspended and has no virtual time).
 */
void tps6594_seq_flush(TPS6594State *s);
/*
 * The I2C2 interface (SLVSEA7B 8.5: GPIO1/GPIO2 as SCL_I2C2/SDA_I2C2):
 * page 4, the watchdog, answers at I2C2_ID on @bus (the EVM: MCU_I2C0).
 * The same from the command line: -device tps6594-i2c2,bus=,address=,
 * pmic=<the tps6594>.
 */
void tps6594_attach_i2c2(TPS6594State *s, I2CBus *bus, uint8_t addr);
/* A register write or read as over I2C, for board code (no bus traffic). */
void tps6594_reg_write(TPS6594State *s, uint8_t page, uint8_t reg,
                       uint8_t val);
uint8_t tps6594_reg_read(TPS6594State *s, uint8_t page, uint8_t reg);

#endif
