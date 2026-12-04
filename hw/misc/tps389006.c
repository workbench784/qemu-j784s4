/*
 * TI TPS389006-Q1 six-channel I2C overvoltage/undervoltage supervisor
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance: TI data sheet SNVSBM4D "TPS389006/08-Q1, TPS389R0-Q1
 * Multichannel Overvoltage and Undervoltage I2C Programmable Voltage
 * Supervisor and Monitor" (March 2022, revised October 2024),
 * downloads/tps389006/. Taken from it:
 *  - register map, reset values and access types: 7.5 (Tables 7-9/7-10
 *    bank 0, 7-92/7-93 bank 1) and the field tables 7-11 to 7-168;
 *  - NIRQ (latched, active-low open drain, W1C once the cause is gone):
 *    7.3.6 and the INT_* field tables 7-13 to 7-23;
 *  - thresholds and ADC code (0.2 V + 5 mV * code, x4 with VRANGE_MULT):
 *    7.3.7 Equation 2, Tables 7-110 to 7-113, 7-30;
 *  - which faults each mode monitors: 7.4.3, Table 7-8; auto-mask: 7.3.2
 *    Table 7-2, SEQ_TOUT Tables 7-164/7-165 (code + 1 ms);
 *  - register protection: 7.3.10 Tables 7-5 to 7-7, PROT1/2 7-87/7-88;
 *  - PEC (CRC-8, x^8 + x^2 + x + 1, init 0): 7.3.3 Tables 7-3/7-4;
 *  - BIST and FAILSAFE: 7.4.1, 7.4.2, TEST_INFO Table 7-25;
 *  - I2C address 0x30-0x37 by the ADDR strap: 6.5, I2CADDR Table 7-90;
 *  - the OFF threshold (200 mV): SEQ_UP_THLD Table 7-167;
 *  - sequence logging: 7.3.8, 7.4.3.3, 7.4.3.4, INT_SEQ_* Tables 7-17 to
 *    7-20, SEQ_REC_STAT/SEQ_OW_STAT/SEQ_ORD_STAT 7-27 to 7-29, the logs
 *    and timestamps 7-38 to 7-85, VMON_MISC 7-95, IEN_SEQ_* 7-101 to
 *    7-104, SEQ_REC_CTL 7-159, SEQ_SYNC/UP/DN_THLD 7-166 to 7-168, the
 *    expected orders 7-169 to 7-200.
 * From TI's PDN guide SLVUCI2 (2.1, Figure 2-4): the TPS389006004-Q1 "SVS-A"
 * of TI's J784S4 power
 * design on WKUP_I2C0 with ACT and nSLEEP tied high (VDD_MCUIO_3V3),
 * NIRQ to PMIC GPIO8 (MAIN_PWRGRP_IRQn), MON1-6 = VDD_CPU_AVS,
 * VDD_CORE_0V8, VDA_PLL_1V8, VDA_PHY_1V8, VDD1_DDR_1V8, VDD_IO_3V3: the
 * defaults of the act/sleep levels and of the monitored voltages.
 *
 * Interface:
 *  - I2C target ("address" 0x30-0x37); register pointer byte then data,
 *    repeated start for reads; PEC when VMON_MISC.EN_PEC is set.
 *  - GPIO out "nirq" (1 = released/high, 0 = asserted low).
 *  - GPIO in "act", "sleep" (pin levels; the properties "act-level" and
 *    "sleep-level" give them until something drives them).
 *  - QOM properties "mon1-microvolt" ... "mon6-microvolt" (settable at
 *    any time, the voltage seen on MONn, the differential MON-RS value
 *    for MON1/2), "bist-fail" (the BIST at POR fails), "soc-if"
 *    (DEV_CFG.SOC_IF), "temperature" (junction, degC, default 25,
 *    settable at any time), read-only "nirq" (the pin level).
 *  - Thermal shutdown (6.5 TSD 155 degC typ, hysteresis 20; Tables
 *    7-21, 7-105): above 155 degC the TSD fault is present until the
 *    junction is back below 135 degC; INT_CONTROL.F_TSD latches it while
 *    IEN_CONTROL.TSD is 1 (and so asserts NIRQ), a write-1-to-clear
 *    clears it only once the fault has gone.
 *
 * Not modelled: the SYNC pin to other supervisors (the sequence count
 * is this device's own; VMON_CTL.SYNC_RST/FORCE_SYNC do nothing), the
 * NRST output (TPS389R0 only), the LF low-pass (FC_LF: an LF fault is
 * seen as soon as the ADC code passes its threshold); the runtime
 * register CRC, NIRQ/SYNC pin, ECC, LDO, oscillator and ADDR pin
 * faults (their flags never set); BIST and
 * configuration-load time (done at once); auto-mask on ACT 1->0 and
 * SLEEP 1->0 (in those modes the masked faults are not monitored
 * anyway, Table 7-8); the TPS389008's channels 7/8 (registers stored).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/misc/tps389006.h"
#include "migration/vmstate.h"

#define NCH             6

/* bank 0 (Table 7-9) */
#define B0_INT_SRC      0x10
#define B0_INT_MONITOR  0x11
#define B0_INT_UVHF     0x12
#define B0_INT_UVLF     0x14
#define B0_INT_OVHF     0x16
#define B0_INT_OVLF     0x18
#define B0_INT_SEQ_ON   0x1a
#define B0_INT_SEQ_OFF  0x1c
#define B0_INT_SEQ_EXS  0x1e
#define B0_INT_SEQ_ENS  0x20
#define B0_INT_CONTROL  0x22
#define B0_INT_TEST     0x23
#define B0_INT_VENDOR   0x24
#define B0_VMON_STAT    0x30
#define B0_TEST_INFO    0x31
#define B0_OFF_STAT     0x32
#define B0_MON_LVL      0x40

/* bank independent */
#define R_BANK_SEL      0xf0
#define R_PROT1         0xf1
#define R_PROT2         0xf2
#define R_PROT_MON      0xf3
#define R_I2CADDR       0xf9
#define R_DEV_CFG       0xfa

/* bank 1 (Table 7-92) */
#define B1_VMON_CTL     0x10
#define B1_VMON_MISC    0x11
#define B1_TEST_CFG     0x12
#define B1_IEN_UVHF     0x13
#define B1_IEN_UVLF     0x14
#define B1_IEN_OVHF     0x15
#define B1_IEN_OVLF     0x16
#define B1_IEN_CONTROL  0x1b
#define B1_IEN_TEST     0x1c
#define B1_MON_CH_EN    0x1e
#define B1_VRANGE_MULT  0x1f
#define B1_CH(n)        (0x20 + 0x10 * (n))     /* + 0..5 */
#define CH_UV_HF        0
#define CH_OV_HF        1
#define CH_UV_LF        2
#define CH_OV_LF        3
#define CH_FLT_HF       4
#define B1_TI_CONTROL   0x9f
#define B1_SEQ_REC_CTL  0xa0
#define B1_AMSK_ON      0xa1
#define B1_AMSK_EXS     0xa3
#define B1_AMSK_ENS     0xa4
#define B1_SEQ_TOUT_MSB 0xa5
#define B1_SEQ_TOUT_LSB 0xa6

#define VMON_CTL_SLP_PWR    0x20
#define VMON_CTL_RESET_PROT 0x08
#define VMON_CTL_SYNC_RST   0x04
#define VMON_CTL_FORCE_SYNC 0x02
#define VMON_CTL_FORCE_NIRQ 0x01
#define VMON_MISC_REQ_PEC   0x02
#define VMON_MISC_EN_PEC    0x01
#define IEN_CONTROL_PEC     0x01
#define IEN_CONTROL_TSD     0x04
#define IEN_TEST_BIST_C     0x02
#define IEN_TEST_BIST       0x01
#define INT_CONTROL_F_PEC   0x01
#define INT_CONTROL_F_TSD   0x04
#define TSD_RISE            155     /* degC, 6.5 TSD typ */
#define TSD_FALL            135     /* TSD - TSD Hys (20) */
#define INT_TEST_I_BIST_C   0x02
#define INT_TEST_BIST       0x01
#define TEST_INFO_BIST_L    0x02
#define TI_CONTROL_ENTER_BIST 0x80
#define SEQ_REC_CTL_SEQ     0x60

/* PROT1/PROT2 group bits (Table 7-5) */
#define PROT_SEQ        0x01
#define PROT_MON        0x02
#define PROT_IEN        0x04
#define PROT_CFG        0x08
#define PROT_WRKS       0x10
#define PROT_WRKC       0x20

/* fault kinds, per channel */
#define F_UVHF          0x1
#define F_UVLF          0x2
#define F_OVHF          0x4
#define F_OVLF          0x8

#define OFF_THRESHOLD_UV 200000

typedef enum { RT_NONE, RT_RW, RT_RO, RT_W1C } RegType;

struct TPS389006State {
    I2CSlave parent_obj;

    qemu_irq nirq;
    QEMUTimer *amsk_timer;
    QEMUTimer *deb_timer[NCH * 2];      /* HF debounce: UV n, OV NCH + n */

    uint8_t regs[2][256];       /* bank independent ones in regs[0] */
    uint8_t ptr;
    uint8_t wr_count;           /* bytes of this write transfer */
    uint8_t rd_count;           /* bytes of this read transfer */
    uint8_t held;               /* PEC: the data byte awaiting its PEC */
    bool have_held;
    uint8_t crc;                /* PEC over this transaction so far */
    uint8_t amsk;               /* channels under auto-mask */
    bool act, sleep;            /* pin levels */
    bool failsafe;
    bool bist_done;
    bool nirq_level;
    uint8_t hf_raw;             /* HF comparator outputs, bit n: UV */
    uint8_t hf_ovraw;           /* ... OV */
    uint8_t hf_deb;             /* after the FLT_HF debounce */
    uint8_t hf_ovdeb;
    uint8_t lf_hold;            /* LF faults held by the hysteresis */
    uint8_t lf_ovhold;
    QEMUTimer *seq_timer;       /* end of a sequence recording */
    int64_t seq_start_ns;       /* its start, for the timestamps */
    int64_t sync_end_ns;        /* end of the present SYNC pulse */
    uint8_t seq;                /* the sequence recorded, SEQ[1:0] */
    uint8_t sync_count;         /* the tag counter (SEQ_ORD_STAT) */
    uint8_t seq_tagged;         /* channels tagged in this recording */
    uint8_t seq_above;          /* channels above the tagging threshold */
    uint8_t seq_read[4];        /* SEQ_*_LOG[n] read since data came */
    uint16_t ts_read;           /* SEQ_TIME_xSB read since data came */
    bool seq_log_ok, seq_ts_ok; /* this recording may write the logs */

    /* board side */
    uint32_t uv[NCH];
    bool act_level, sleep_level;
    bool bist_fail;
    bool soc_if;
    int32_t temperature;        /* junction, degC */
    bool tsd_hot;               /* TSD fault present */
};

/*
 * The register map: type, reset value, writable bits, protection group
 * (PROT_*; PROT_MON with *ch set). Bank 0 rows: Table 7-9, bank 1 rows:
 * Table 7-92 and Table 7-6 for the groups.
 */
static RegType tps389006_reg_info(int bank, uint8_t a, uint8_t *reset,
                                  uint8_t *wmask, uint8_t *group, int *ch)
{
    *reset = 0;
    *wmask = 0;
    *group = 0;
    *ch = -1;

    switch (a) {
    case R_BANK_SEL:
        *wmask = 0x01;
        return RT_RW;
    case R_PROT1:
    case R_PROT2:
        *wmask = 0x3f;
        return RT_RW;
    case R_PROT_MON:
        /*
         * HW-VERIFY(tps389006): PROT_MON resets to 0x3F (MON1-6 selected); TI: SNVSBM4D heads 7.5.1.79 "Reset = 0xC1", Table 7-89 gives MON[N] 5:0 reset 1b, 7.3.10 says 0xFF; check: read bank 0 register 0xF3 after power-up
         */
        *reset = 0x3f;
        *wmask = 0x3f;
        return RT_RW;
    case R_I2CADDR:
    case R_DEV_CFG:
        return RT_RO;
    }
    if (a >= 0xf0) {
        return RT_NONE;
    }

    if (bank == 0) {
        switch (a) {
        case B0_INT_SRC:
        case B0_INT_MONITOR:
        case B0_VMON_STAT:
        case B0_TEST_INFO:
        case B0_OFF_STAT:
        case 0x34 ... 0x36:     /* SEQ_REC_STAT, SEQ_OW_STAT, SEQ_ORD_STAT */
        case 0x40 ... 0x47:     /* MON_LVL[1-8] */
        case 0x50 ... 0x57:     /* SEQ_ON_LOG */
        case 0x60 ... 0x67:     /* SEQ_OFF_LOG */
        case 0x70 ... 0x77:     /* SEQ_EXS_LOG */
        case 0x80 ... 0x87:     /* SEQ_ENS_LOG */
        case 0x90 ... 0x9f:     /* SEQ_TIME_MSB/LSB */
            return RT_RO;
        case B0_INT_UVHF:
        case B0_INT_UVLF:
        case B0_INT_OVHF:
        case B0_INT_OVLF:
        case B0_INT_SEQ_ON:
        case B0_INT_SEQ_OFF:
        case B0_INT_SEQ_EXS:
        case B0_INT_SEQ_ENS:
            *wmask = 0xff;
            return RT_W1C;
        case B0_INT_CONTROL:
            *wmask = 0x1f;
            return RT_W1C;
        case B0_INT_TEST:
            *wmask = 0x0f;
            return RT_W1C;
        case B0_INT_VENDOR:
            *wmask = 0xfc;
            return RT_W1C;
        }
        return RT_NONE;
    }

    switch (a) {
    case B1_VMON_CTL:
        *wmask = 0xef;
        *group = PROT_WRKC;
        return RT_RW;
    case B1_VMON_MISC:
        *reset = 0x0c;
        *wmask = 0x0f;
        *group = PROT_CFG;
        return RT_RW;
    case B1_TEST_CFG:
        /*
         * HW-VERIFY(tps389006): the OTP has TEST_CFG.AT_POR = 11b (valid configuration, BIST at POR), IEN_CONTROL = 0x00 and IEN_TEST = 0x00 (BIST complete/fail interrupts off), thresholds, enables and filters at the register-map defaults (UV 0x00, OV 0xFF, MON_CH_EN 0x00, VRANGE_MULT 0x00); TI: SNVSBM4D Table 9-3 gives "BIST at POR" for the orderables listed, Table 7-96/7-105/7-106 leave the OTP bits as x, the TPS389006004 of SLVUCI2 is not in Table 9-1/9-3; check: read bank 1 registers 0x10-0x25 after power-up on the board's part
         */
        *reset = 0x03;
        *wmask = 0x0b;
        *group = PROT_CFG;
        return RT_RW;
    case B1_IEN_UVHF ... B1_IEN_OVLF:
        *wmask = 0xff;
        *group = PROT_IEN;
        return RT_RW;
    case 0x17 ... 0x1a:         /* IEN_SEQ_ON/OFF/EXS/ENS */
        *wmask = 0x3f;
        *group = PROT_IEN;
        return RT_RW;
    case B1_IEN_CONTROL:
        *wmask = 0x17;
        *group = PROT_IEN;
        return RT_RW;
    case B1_IEN_TEST:
        *wmask = 0x0b;
        *group = PROT_IEN;
        return RT_RW;
    case 0x1d:                  /* IEN_VENDOR: all reserved */
        *group = PROT_IEN;
        return RT_RW;
    case B1_MON_CH_EN:
    case B1_VRANGE_MULT:
        *wmask = 0xff;
        *group = PROT_CFG;
        return RT_RW;
    case B1_TI_CONTROL:
        *reset = 0x02;
        *wmask = 0xe7;
        return RT_RW;
    case B1_SEQ_REC_CTL:
        *wmask = 0xff;
        *group = PROT_WRKS;
        return RT_RW;
    case 0xa1 ... 0xa4:         /* AMSK_ON/OFF/EXS/ENS */
        /*
         * HW-VERIFY(tps389006): AMSK_EXS and AMSK_ENS are in the IEN protection group like AMSK_ON/OFF, SEQ_SYNC and the SEQ_*_EXP registers in the SEQ group, SEQ_REC_CTL in WRKS; TI: SNVSBM4D Table 7-6 lists only AMSK_ON/OFF, SEQ_TOUT_MSB/LSB and SEQ_UP/DN_THLD; check: set PROT1 = PROT2 = 0x15, write bank 1 0xA3, 0xA7, 0xB0, 0xA0 and read them back
         */
        *reset = 0xff;
        *wmask = 0xff;
        *group = PROT_IEN;
        return RT_RW;
    case 0xa5 ... 0xa9:         /* SEQ_TOUT_MSB/LSB, SEQ_SYNC, SEQ_UP/DN_THLD */
        *reset = a == 0xa8 ? 0x1f : 0x00;
        *wmask = 0xff;
        *group = PROT_SEQ;
        return RT_RW;
    case 0xb0 ... 0xb7:
    case 0xc0 ... 0xc7:
    case 0xd0 ... 0xd7:
    case 0xe0 ... 0xe7:         /* SEQ_*_EXP[1-8] */
        *wmask = 0xff;
        *group = PROT_SEQ;
        return RT_RW;
    }
    if (a >= 0x20 && a <= 0x95 && (a & 0xf) <= 5) {
        *ch = (a >> 4) - 2;
        *group = PROT_MON;
        switch (a & 0xf) {
        case CH_OV_HF:
        case CH_OV_LF:
            *reset = 0xff;
            *wmask = 0xff;
            break;
        case 5:                 /* FC_LF: NRST map 4:3, cutoff 2:0 */
            *reset = 0x14;
            *wmask = 0x1f;
            break;
        default:                /* UV_HF, UV_LF, FLT_HF */
            *wmask = 0xff;
            break;
        }
        return RT_RW;
    }
    return RT_NONE;
}

static int tps389006_bank(TPS389006State *s, uint8_t a)
{
    return a >= 0xf0 ? 0 : s->regs[0][R_BANK_SEL] & 1;
}

/* ADC code of channel n: 7.3.7 Equation 2, 0.2 V + 5 mV * code (x4) */
static uint8_t tps389006_adc(TPS389006State *s, int n)
{
    uint32_t mult = s->regs[1][B1_VRANGE_MULT] & (1 << n) ? 4 : 1;
    uint32_t v = s->uv[n] / mult;
    uint32_t code;

    if (v <= 200000) {
        return 0;
    }
    code = (v - 200000 + 2500) / 5000;
    return code > 255 ? 255 : code;
}

/* Threshold register value of channel n in microvolts (Table 7-110) */
static uint32_t tps389006_thr_uv(TPS389006State *s, int n, int off)
{
    uint32_t mult = s->regs[1][B1_VRANGE_MULT] & (1 << n) ? 4 : 1;

    return (200000 + 5000 * s->regs[1][B1_CH(n) + off]) * mult;
}

/*
 * The fault conditions present on channel n now: HF on the comparator
 * path (the voltage against the threshold), LF on the ADC path (the
 * 8-bit code against the threshold code). Tables 7-13 to 7-16: below
 * UV, above OV.
 */
static uint8_t tps389006_cond(TPS389006State *s, int n)
{
    uint8_t f = 0;

    if (s->hf_deb & (1 << n)) {
        f |= F_UVHF;
    }
    if (s->hf_ovdeb & (1 << n)) {
        f |= F_OVHF;
    }
    if (s->lf_hold & (1 << n)) {
        f |= F_UVLF;
    }
    if (s->lf_ovhold & (1 << n)) {
        f |= F_OVLF;
    }
    return f;
}

/*
 * 6.5 VHYS_HF (typical): 5 mV up to 1.475 V on the pin, 9 mV up to
 * 2.95 V, 17 mV above.
 *
 * HW-VERIFY(tps389006): the hysteresis is the typical value of its
 * range, taken at the threshold voltage; TI: SNVSBM4D 6.5 gives VHYS_HF
 * typical 5/9/17 mV, maximum 11/16/28 mV, "with respect of the
 * tripoint"; check: ramp MON1 down through UV_HF and back up in 1 mV
 * steps and note where INT_UVHF can be cleared
 */
static uint32_t tps389006_hyst_uv(uint32_t thr)
{
    return thr <= 1475000 ? 5000 : thr <= 2950000 ? 9000 : 17000;
}

/* FLT_HF[n] UV_DEB / OV_DEB code to ns: 0.1 us << code, 102.4 us max */
static int64_t tps389006_deb_ns(uint8_t code)
{
    return 100LL << (code > 10 ? 10 : code);
}

/*
 * The comparators (7.3.5): HF on the pin voltage with VHYS_HF, each
 * output reaching the fault logic only once it has been stable for its
 * FLT_HF debounce time (Table 7-114: "dont assert until output is
 * stable for debounce time"); LF on the ADC code with VHYS_LF, which is
 * two codes in either range (6.5: 10 mV at 1x, 40 mV at 4x).
 *
 * HW-VERIFY(tps389006): a fault output falls at once when the
 * comparator releases (only the assertion is debounced); TI: Table
 * 7-114 says only "dont assert until output is stable"; check: glitch
 * MON1 below UV_HF for less than UV_DEB after a long fault and read
 * INT_MONITOR.
 */
static void tps389006_comparators(TPS389006State *s)
{
    uint8_t *b1 = s->regs[1];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int n = 0; n < NCH; n++) {
        uint8_t *ch = &b1[B1_CH(n)];
        uint8_t bit = 1 << n;
        uint32_t uvt = tps389006_thr_uv(s, n, CH_UV_HF);
        uint32_t ovt = tps389006_thr_uv(s, n, CH_OV_HF);
        uint8_t adc = tps389006_adc(s, n);
        bool uv, ov;

        uv = s->hf_raw & bit ? s->uv[n] < uvt + tps389006_hyst_uv(uvt)
                             : s->uv[n] < uvt;
        ov = s->hf_ovraw & bit ? s->uv[n] + tps389006_hyst_uv(ovt) > ovt
                               : s->uv[n] > ovt;
        if (uv != !!(s->hf_raw & bit)) {
            s->hf_raw ^= bit;
            s->hf_deb &= ~bit;
            if (uv) {
                timer_mod(s->deb_timer[n],
                          now + tps389006_deb_ns(ch[CH_FLT_HF] & 0xf));
            } else {
                timer_del(s->deb_timer[n]);
            }
        }
        if (ov != !!(s->hf_ovraw & bit)) {
            s->hf_ovraw ^= bit;
            s->hf_ovdeb &= ~bit;
            if (ov) {
                timer_mod(s->deb_timer[NCH + n],
                          now + tps389006_deb_ns(ch[CH_FLT_HF] >> 4));
            } else {
                timer_del(s->deb_timer[NCH + n]);
            }
        }

        if (s->lf_hold & bit ? adc < ch[CH_UV_LF] + 2 : adc < ch[CH_UV_LF]) {
            s->lf_hold |= bit;
        } else {
            s->lf_hold &= ~bit;
        }
        if (s->lf_ovhold & bit ? adc + 2 > ch[CH_OV_LF]
                               : adc > ch[CH_OV_LF]) {
            s->lf_ovhold |= bit;
        } else {
            s->lf_ovhold &= ~bit;
        }
    }
}

static bool tps389006_nirq_asserted(TPS389006State *s)
{
    uint8_t *b0 = s->regs[0];

    return s->failsafe || (s->regs[1][B1_VMON_CTL] & VMON_CTL_FORCE_NIRQ) ||
           b0[B0_INT_UVHF] || b0[B0_INT_UVLF] || b0[B0_INT_OVHF] ||
           b0[B0_INT_OVLF] || b0[B0_INT_SEQ_ON] || b0[B0_INT_SEQ_OFF] ||
           b0[B0_INT_SEQ_EXS] || b0[B0_INT_SEQ_ENS] || b0[B0_INT_CONTROL] ||
           b0[B0_INT_TEST] || b0[B0_INT_VENDOR];
}

static void tps389006_set_nirq(TPS389006State *s, bool force)
{
    bool level = !tps389006_nirq_asserted(s);

    if (force || level != s->nirq_level) {
        s->nirq_level = level;
        qemu_set_irq(s->nirq, level);
    }
}

/*
 * Latch the faults that the present mode monitors (Table 7-8) on the
 * enabled channels whose interrupt is enabled (the INT_* bits read 0
 * "or interrupt disabled", Tables 7-13 to 7-16), then drive NIRQ.
 */
static void tps389006_update(TPS389006State *s)
{
    uint8_t *b1 = s->regs[1];
    uint8_t en = b1[B1_MON_CH_EN] & ((1 << NCH) - 1);
    uint8_t mon[4] = { 0 };     /* channels monitored for UVHF UVLF OVHF OVLF */
    static const uint8_t ien[4] = { B1_IEN_UVHF, B1_IEN_UVLF,
                                    B1_IEN_OVHF, B1_IEN_OVLF };
    static const uint8_t flag[4] = { B0_INT_UVHF, B0_INT_UVLF,
                                     B0_INT_OVHF, B0_INT_OVLF };

    tps389006_comparators(s);

    /* 7.3.2: a channel leaves auto-mask once it is above UVLF */
    for (int n = 0; n < NCH; n++) {
        if ((s->amsk & (1 << n)) &&
            tps389006_adc(s, n) >= b1[B1_CH(n) + CH_UV_LF]) {
            s->amsk &= ~(1 << n);
        }
    }

    if (!s->failsafe) {
        if (!s->act) {
            /* IDLE: OVLF only */
            mon[3] = en;
        } else if (s->sleep) {
            /* ACTIVE: all four; auto-masked channels OVLF only */
            mon[0] = mon[1] = mon[2] = en & ~s->amsk;
            mon[3] = en;
        } else {
            /* SLEEP (SLP_PWR 1) / DEEP SLEEP (0): AMSK_ENS assigns */
            uint8_t slp = b1[B1_AMSK_ENS] & en, nslp = en & ~slp;

            if (b1[B1_VMON_CTL] & VMON_CTL_SLP_PWR) {
                mon[0] = mon[1] = mon[2] = nslp;
                mon[3] = en;
            } else {
                mon[0] = mon[2] = nslp;
            }
        }
        for (int n = 0; n < NCH; n++) {
            uint8_t c = tps389006_cond(s, n);

            for (int k = 0; k < 4; k++) {
                if ((c & (1 << k)) && (mon[k] & b1[ien[k]] & (1 << n))) {
                    s->regs[0][flag[k]] |= 1 << n;
                }
            }
        }
    }
    /*
     * HW-VERIFY(tps389006): during thermal shutdown the device keeps monitoring and answering I2C (only F_TSD is added), and F_TSD latches in every mode (also IDLE, SLEEP, failsafe); TI: SNVSBM4D 6.5 gives TSD 155 degC and 20 degC hysteresis, Table 7-21 F_TSD and Table 7-105 its enable, nothing on what else stops; check: heat the part above 155 degC with IEN_CONTROL = 0x04 and read bank 0 0x22 and 0x40-0x45
     */
    if (s->tsd_hot && (b1[B1_IEN_CONTROL] & IEN_CONTROL_TSD)) {
        s->regs[0][B0_INT_CONTROL] |= INT_CONTROL_F_TSD;
    }
    tps389006_set_nirq(s, false);
}

static void tps389006_amsk_start(TPS389006State *s, uint8_t mask)
{
    uint8_t *b1 = s->regs[1];
    uint32_t ms = ((b1[B1_SEQ_TOUT_MSB] << 8) | b1[B1_SEQ_TOUT_LSB]) + 1;

    s->amsk = mask & ((1 << NCH) - 1);
    timer_mod(s->amsk_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              (int64_t)ms * SCALE_MS);
}

static void tps389006_deb_timeout(void *opaque)
{
    TPS389006State *s = opaque;

    /* a raw output with no debounce pending has been stable long enough */
    for (int i = 0; i < NCH * 2; i++) {
        if (timer_pending(s->deb_timer[i])) {
            continue;
        }
        if (i < NCH) {
            s->hf_deb |= s->hf_raw & (1 << i);
        } else {
            s->hf_ovdeb |= s->hf_ovraw & (1 << (i - NCH));
        }
    }
    tps389006_update(s);
}

static void tps389006_amsk_timeout(void *opaque)
{
    TPS389006State *s = opaque;

    s->amsk = 0;
    tps389006_update(s);
}

/*
 * Sequence logging, 7.4.3.3 and 7.4.3.4. seq: 0 Power ON (ACT 0->1),
 * 1 Power OFF (ACT 1->0), 2 Sleep Exit (SLEEP 0->1), 3 Sleep Entry
 * (SLEEP 1->0), the SEQ[1:0] coding of Tables 7-27 and 7-159.
 */
#define B0_SEQ_REC_STAT     0x34
#define B0_SEQ_OW_STAT      0x35
#define B0_SEQ_ORD_STAT     0x36
#define B0_SEQ_LOG(seq)     (0x50 + 0x10 * (seq))
#define B0_SEQ_TIME(n)      (0x90 + 2 * (n))
#define B0_INT_SEQ(seq)     (B0_INT_SEQ_ON + 2 * (seq))
#define B1_IEN_SEQ(seq)     (0x17 + (seq))
#define B1_SEQ_SYNC         0xa7
#define B1_SEQ_UP_THLD      0xa8
#define B1_SEQ_DN_THLD      0xa9
#define B1_SEQ_EXP(seq)     (0xb0 + 0x10 * (seq))
#define REC_STAT_ACTIVE     0x80
#define REC_STAT_TS         0x10    /* TS_RDY, TS_OW, TS_ACK */
#define REC_STAT_SEQ(seq)   (0x08 >> (seq))  /* *_RDY, *_OW, *_ACK */
#define VMON_MISC_EN_TS_OW  0x08
#define VMON_MISC_EN_SEQ_OW 0x04
#define SEQ_REC_CTL_START   0x80
#define SEQ_LSB_NS          50000   /* tSEQ_LSB, 7.3.8 Equation 3 */

static uint8_t tps389006_seq_en(TPS389006State *s)
{
    return s->regs[1][B1_MON_CH_EN] & ((1 << NCH) - 1);
}

/*
 * Whether channel n is above its tagging threshold: SEQ_UP_THLD for the
 * rising sequences (ON, Sleep Exit), SEQ_DN_THLD for the falling ones;
 * bit set: UV_LF[n], clear: the OFF threshold (Tables 7-167, 7-168).
 */
static bool tps389006_seq_above(TPS389006State *s, int n)
{
    bool up = !(s->seq & 1);
    uint8_t sel = s->regs[1][up ? B1_SEQ_UP_THLD : B1_SEQ_DN_THLD];
    uint32_t thr = sel & (1 << n) ? tps389006_thr_uv(s, n, CH_UV_LF)
                                  : OFF_THRESHOLD_UV;

    return s->uv[n] >= thr;
}

/*
 * 7.4.3.3.1 step 5: tagging stops; REC_ACTIVE clears and the data
 * written is flagged ready.
 *
 * HW-VERIFY(tps389006): SEQ_REC_STAT.SEQ keeps the last sequence recorded once REC_ACTIVE clears; TI: SNVSBM4D Table 7-27 "Current sequence being recorded", silent on its value between recordings; check: let ACT 1->0 record to its timeout and read SEQ_REC_STAT (0x34 here)
 *
 * HW-VERIFY(tps389006): at the timeout an enabled channel never tagged reads 0 in its log and is compared with its expected value like a tagged one; TI: SNVSBM4D 7.4.3.3.1 5c "If any rail has a tag not matching the configured value in SEQ_ON_EXP[N] register, NIRQ is asserted", silent on a rail that never passed its threshold; check: set SEQ_ON_EXP[1] = 1, IEN_SEQ_ON = 0x01, keep MON1 low through ACT 0->1 and the timeout, read SEQ_ON_LOG[1] and INT_SEQ_ON
 */
static void tps389006_seq_end(TPS389006State *s)
{
    uint8_t *b0 = s->regs[0], *b1 = s->regs[1];
    uint8_t miss = tps389006_seq_en(s) & ~s->seq_tagged;

    if (!(b0[B0_SEQ_REC_STAT] & REC_STAT_ACTIVE)) {
        return;
    }
    timer_del(s->seq_timer);
    if (s->seq_log_ok) {
        for (int n = 0; n < NCH; n++) {
            if ((miss & (1 << n)) &&
                b0[B0_SEQ_LOG(s->seq) + n] != b1[B1_SEQ_EXP(s->seq) + n] &&
                (b1[B1_IEN_SEQ(s->seq)] & (1 << n))) {
                b0[B0_INT_SEQ(s->seq)] |= 1 << n;
            }
        }
        b0[B0_SEQ_REC_STAT] |= REC_STAT_SEQ(s->seq);
        s->seq_read[s->seq] = 0;
    }
    if (s->seq_ts_ok) {
        b0[B0_SEQ_REC_STAT] |= REC_STAT_TS;
        s->ts_read = 0;
    }
    b0[B0_SEQ_REC_STAT] &= ~REC_STAT_ACTIVE;
}

/*
 * 7.4.3.3.1 step 1 (and the same for the other three sequences and for
 * SEQ_REC_CTL.REC_START): the counter to 0, REC_ACTIVE and SEQ, the
 * overwrite rules of VMON_MISC.EN_SEQ_OW/EN_TS_OW, the timer started.
 *
 * HW-VERIFY(tps389006): a recording allowed to write clears its SEQ_*_LOG and the SEQ_TIME registers at its start, a new transition while one records ends that one first (as at its timeout), and SEQ_TOUT times all four sequences; TI: SNVSBM4D 7.4.3.3.1 1c-1g "overwritten with new data", "(re)started", Table 7-1 names an enable and a sleep sequence timeout but the register map has only SEQ_TOUT_MSB/LSB; check: record ACT 0->1 with MON1 and MON2 rising, then again with only MON1 rising, and read SEQ_ON_LOG[2] and SEQ_TIME_xSB[2]; time REC_ACTIVE after a SLEEP edge
 */
static void tps389006_seq_start(TPS389006State *s, int seq)
{
    uint8_t *b0 = s->regs[0], *b1 = s->regs[1];
    uint8_t misc = b1[B1_VMON_MISC];
    uint32_t ms = ((b1[B1_SEQ_TOUT_MSB] << 8) | b1[B1_SEQ_TOUT_LSB]) + 1;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t *stat = &b0[B0_SEQ_REC_STAT];

    tps389006_seq_end(s);
    s->seq = seq;
    s->sync_count = 0;
    b0[B0_SEQ_ORD_STAT] = 0;
    s->seq_tagged = 0;
    s->seq_above = 0;
    for (int n = 0; n < NCH; n++) {
        if (tps389006_seq_above(s, n)) {
            s->seq_above |= 1 << n;
        }
    }
    s->seq_log_ok = (misc & VMON_MISC_EN_SEQ_OW) ||
                    !(*stat & REC_STAT_SEQ(seq));
    if (*stat & REC_STAT_SEQ(seq)) {
        b0[B0_SEQ_OW_STAT] |= REC_STAT_SEQ(seq);
    }
    s->seq_ts_ok = (misc & VMON_MISC_EN_TS_OW) || !(*stat & REC_STAT_TS);
    if (*stat & REC_STAT_TS) {
        b0[B0_SEQ_OW_STAT] |= REC_STAT_TS;
    }
    if (s->seq_log_ok) {
        memset(&b0[B0_SEQ_LOG(seq)], 0, NCH);
    }
    if (s->seq_ts_ok) {
        memset(&b0[B0_SEQ_TIME(0)], 0, 2 * NCH);
    }
    *stat = (*stat & 0x1f) | REC_STAT_ACTIVE | (seq << 5);
    s->seq_start_ns = now;
    timer_mod(s->seq_timer, now + (int64_t)ms * SCALE_MS);
}

/*
 * 7.4.3.3.1 step 4: a channel passing its threshold in the sequence's
 * direction is tagged with the SYNC count, its timestamp logged in
 * 50 us steps, and the tag compared with SEQ_*_EXP[n] (INT_SEQ_* per
 * IEN_SEQ_*), each only where the overwrite rules let it write.
 *
 * HW-VERIFY(tps389006): each tagging drives one SYNC pulse (SEQ_SYNC: 50 us + 10 us * code) whose falling edge counts, so the first rail is tagged 1 and rails passing within one pulse share a tag; TI: SNVSBM4D Table 7-29 "the number of SYNC falling edges detected, and used as tag value", 7.4.3.3.1 1a the counter reset to 0, silent on when one device pulses SYNC; check: one device, SEQ_SYNC = 0, raise MON1, then MON2 100 us later, then MON3 20 us after that, read SEQ_ON_LOG[1-3] and SEQ_ORD_STAT
 */
static void tps389006_seq_track(TPS389006State *s)
{
    uint8_t *b0 = s->regs[0], *b1 = s->regs[1];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    bool up = !(s->seq & 1);
    uint8_t en = tps389006_seq_en(s);

    if (!(b0[B0_SEQ_REC_STAT] & REC_STAT_ACTIVE)) {
        return;
    }
    for (int n = 0; n < NCH; n++) {
        uint8_t bit = 1 << n;
        bool above = tps389006_seq_above(s, n);
        bool was = s->seq_above & bit;
        int64_t t;

        s->seq_above = above ? s->seq_above | bit : s->seq_above & ~bit;
        if ((up ? !above || was : above || !was) ||
            !(en & bit) || (s->seq_tagged & bit)) {
            continue;
        }
        s->seq_tagged |= bit;
        if (s->sync_count == 0 || now >= s->sync_end_ns) {
            if (s->sync_count < 0xff) {
                s->sync_count++;
            }
            s->sync_end_ns = now + (50 + 10 * b1[B1_SEQ_SYNC]) * SCALE_US;
            b0[B0_SEQ_ORD_STAT] = s->sync_count;
        }
        if (s->seq_log_ok) {
            b0[B0_SEQ_LOG(s->seq) + n] = s->sync_count;
            if (s->sync_count != b1[B1_SEQ_EXP(s->seq) + n] &&
                (b1[B1_IEN_SEQ(s->seq)] & bit)) {
                b0[B0_INT_SEQ(s->seq)] |= bit;
            }
        }
        if (s->seq_ts_ok) {
            t = (now - s->seq_start_ns) / SEQ_LSB_NS;
            t = MIN(t, 0xffff);
            b0[B0_SEQ_TIME(n)] = t >> 8;
            b0[B0_SEQ_TIME(n) + 1] = t;
        }
    }
}

static void tps389006_seq_timeout(void *opaque)
{
    TPS389006State *s = opaque;

    tps389006_seq_end(s);
    tps389006_update(s);
}

/*
 * Tables 7-27: with EN_SEQ_OW (EN_TS_OW) set, *_RDY (TS_RDY) clears once
 * the log (timestamp) registers of every enabled channel have been read.
 */
static void tps389006_seq_read(TPS389006State *s, uint8_t a)
{
    uint8_t *b0 = s->regs[0];
    uint8_t misc = s->regs[1][B1_VMON_MISC];
    uint8_t en = tps389006_seq_en(s);

    if (a >= 0x50 && a < 0x90 && (a & 0xf) < NCH) {
        int seq = (a >> 4) - 5;

        s->seq_read[seq] |= 1 << (a & 0xf);
        if ((misc & VMON_MISC_EN_SEQ_OW) && (s->seq_read[seq] & en) == en) {
            b0[B0_SEQ_REC_STAT] &= ~REC_STAT_SEQ(seq);
        }
    } else if (a >= B0_SEQ_TIME(0) && a < B0_SEQ_TIME(NCH)) {
        uint16_t want = 0;

        s->ts_read |= 1 << (a - B0_SEQ_TIME(0));
        for (int n = 0; n < NCH; n++) {
            if (en & (1 << n)) {
                want |= 3 << (2 * n);
            }
        }
        if ((misc & VMON_MISC_EN_TS_OW) && (s->ts_read & want) == want) {
            b0[B0_SEQ_REC_STAT] &= ~REC_STAT_TS;
        }
    }
}

/* 7.4.1: the result goes to TEST_INFO, INT_TEST (per IEN_TEST), FAILSAFE */
static void tps389006_bist(TPS389006State *s)
{
    uint8_t ien = s->regs[1][B1_IEN_TEST];

    s->bist_done = true;
    if (s->bist_fail) {
        s->regs[0][B0_TEST_INFO] |= TEST_INFO_BIST_L;
        if (ien & IEN_TEST_BIST) {
            s->regs[0][B0_INT_TEST] |= INT_TEST_BIST;
        }
        s->failsafe = true;
    } else {
        s->regs[0][B0_TEST_INFO] &= ~0x0f;
        if (ien & IEN_TEST_BIST_C) {
            s->regs[0][B0_INT_TEST] |= INT_TEST_I_BIST_C;
        }
    }
}

/* Power-on reset: registers from the OTP/map defaults, BIST if AT_POR */
static void tps389006_por(TPS389006State *s)
{
    for (int bank = 0; bank < 2; bank++) {
        for (int a = 0; a < 256; a++) {
            uint8_t reset, wmask, group;
            int ch;

            if (bank == 1 && a >= 0xf0) {
                continue;
            }
            tps389006_reg_info(bank, a, &reset, &wmask, &group, &ch);
            s->regs[bank][a] = reset;
        }
    }
    s->failsafe = false;
    s->bist_done = false;
    s->amsk = 0;
    timer_del(s->amsk_timer);
    for (int i = 0; i < NCH * 2; i++) {
        timer_del(s->deb_timer[i]);
    }
    s->hf_raw = s->hf_ovraw = s->hf_deb = s->hf_ovdeb = 0;
    s->lf_hold = s->lf_ovhold = 0;
    timer_del(s->seq_timer);
    s->seq = 0;
    s->sync_count = 0;
    s->seq_tagged = s->seq_above = 0;
    memset(s->seq_read, 0, sizeof(s->seq_read));
    s->ts_read = 0;
    s->seq_log_ok = s->seq_ts_ok = false;
    if (s->regs[1][B1_TEST_CFG] & 0x03) {
        tps389006_bist(s);
    }
    tps389006_update(s);
}

static uint8_t tps389006_read(TPS389006State *s, uint8_t a)
{
    int bank = tps389006_bank(s, a);
    uint8_t *b0 = s->regs[0];
    uint8_t reset, wmask, group, v;
    int ch;

    if (tps389006_reg_info(bank, a, &reset, &wmask, &group, &ch) == RT_NONE) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps389006: read of reserved "
                      "register 0x%02x (bank %d)\n", a, bank);
        return 0;
    }
    if (a == R_I2CADDR) {
        /* ADDR_NVM 6:3 = 0110b (0x30), ADDR_STRAP 2:0 */
        return I2C_SLAVE(s)->address & 0x7f;
    }
    if (a == R_DEV_CFG) {
        return s->soc_if;
    }
    if (bank == 1) {
        return s->regs[1][a];
    }
    tps389006_seq_read(s, a);
    switch (a) {
    case B0_INT_SRC:
        return (b0[B0_INT_VENDOR] ? 0x80 : 0) |
               (b0[B0_INT_TEST] ? 0x04 : 0) |
               (b0[B0_INT_CONTROL] ? 0x02 : 0) |
               (tps389006_read(s, B0_INT_MONITOR) ? 0x01 : 0);
    case B0_INT_MONITOR:
        return (b0[B0_INT_SEQ_ON] ? 0x80 : 0) |
               (b0[B0_INT_SEQ_OFF] ? 0x40 : 0) |
               (b0[B0_INT_SEQ_EXS] ? 0x20 : 0) |
               (b0[B0_INT_SEQ_ENS] ? 0x10 : 0) |
               (b0[B0_INT_OVLF] ? 0x08 : 0) |
               (b0[B0_INT_OVHF] ? 0x04 : 0) |
               (b0[B0_INT_UVLF] ? 0x02 : 0) |
               (b0[B0_INT_UVHF] ? 0x01 : 0);
    case B0_VMON_STAT:
        /* Table 7-24; ST_VDD 1 (powered), ST_SYNC low only when forced */
        return (s->failsafe ? 0x80 : 0) | (s->bist_done ? 0x40 : 0) | 0x20 |
               (s->nirq_level ? 0x10 : 0) | (s->sleep ? 0x08 : 0) |
               (s->act ? 0x04 : 0) |
               (s->regs[1][B1_VMON_CTL] & VMON_CTL_FORCE_SYNC ? 0 : 0x02);
    case B0_OFF_STAT:
        v = 0;
        for (int n = 0; n < NCH; n++) {
            if (s->uv[n] < OFF_THRESHOLD_UV) {
                v |= 1 << n;
            }
        }
        return v;
    case B0_MON_LVL ... B0_MON_LVL + 7:
        /*
         * HW-VERIFY(tps389006): MON_LVL[n] follows the input in every state and whether the channel is enabled or not; TI: SNVSBM4D Table 7-8 marks ADC/telemetry disabled in IDLE and DEEP SLEEP, silent on what MON_LVL then reads; check: with ACT low read bank 0 0x40-0x45 while the rails are up
         */
        return a - B0_MON_LVL < NCH ? tps389006_adc(s, a - B0_MON_LVL) : 0;
    }
    return b0[a];
}

static bool tps389006_protected(TPS389006State *s, uint8_t group, int ch)
{
    uint8_t p = s->regs[0][R_PROT1] & s->regs[0][R_PROT2];

    if (group == PROT_MON) {
        return (p & PROT_MON) && ch < 8 &&
               (s->regs[0][R_PROT_MON] & (1 << ch));
    }
    return p & group;
}

/*
 * Returns false to NACK: 7.5 "Write accesses to protected registers,
 * invalid registers, or valid registers with invalid data, should be
 * NACK'd".
 * HW-VERIFY(tps389006): a write to a protected register is NACKed and dropped (7.5), a write to a read-only register is ACKed and dropped, a multi-byte write (PEC off) goes to consecutive addresses; TI: SNVSBM4D 7.5 says NACK, Tables 7-87/7-88 "writes ... are ignored", the read-only case and auto-increment are not stated; check: set PROT1 = PROT2 = 0x08 and write bank 1 0x1E from U-Boot (i2c mw), see whether the command reports a NACK
 */
static bool tps389006_write(TPS389006State *s, uint8_t a, uint8_t v)
{
    int bank = tps389006_bank(s, a);
    uint8_t reset, wmask, group;
    int ch;
    RegType t = tps389006_reg_info(bank, a, &reset, &wmask, &group, &ch);
    uint8_t *r = &s->regs[bank][a];

    switch (t) {
    case RT_NONE:
        qemu_log_mask(LOG_GUEST_ERROR, "tps389006: write 0x%02x to reserved "
                      "register 0x%02x (bank %d)\n", v, a, bank);
        return false;
    case RT_RO:
        qemu_log_mask(LOG_GUEST_ERROR, "tps389006: write 0x%02x to read-only "
                      "register 0x%02x (bank %d)\n", v, a, bank);
        return true;
    case RT_W1C:
        v &= wmask;
        if (a >= B0_INT_UVHF && a <= B0_INT_OVLF) {
            /* Tables 7-13 to 7-16: cleared only once the cause is gone */
            static const uint8_t kind[] = { F_UVHF, 0, F_UVLF, 0,
                                            F_OVHF, 0, F_OVLF };
            for (int n = 0; n < NCH; n++) {
                if (tps389006_cond(s, n) & kind[a - B0_INT_UVHF]) {
                    v &= ~(1 << n);
                }
            }
        }
        if (a == B0_INT_CONTROL && s->tsd_hot) {
            /* Table 7-21: F_TSD clears only once the TSD fault has gone */
            v &= ~INT_CONTROL_F_TSD;
        }
        *r &= ~v;
        tps389006_update(s);
        return true;
    case RT_RW:
        break;
    }

    if (bank == 1 && group && tps389006_protected(s, group, ch)) {
        qemu_log_mask(LOG_GUEST_ERROR, "tps389006: write 0x%02x to protected "
                      "register 0x%02x\n", v, a);
        return false;
    }

    switch (a) {
    case R_PROT1:
    case R_PROT2:
        /* 7.3.10: a bit once set stays set until reset */
        *r |= v & wmask;
        return true;
    case R_PROT_MON:
        /*
         * HW-VERIFY(tps389006): PROT_MON is writeable only while MON protection is not set in both PROT1 and PROT2; TI: SNVSBM4D 7.3.10 says it is to be set "prior to PROT1 and PROT2 being set", Table 7-6 puts it in no group; check: set PROT1 = PROT2 = 0x02, write 0xF3 = 0x00 and read it back
         */
        if (s->regs[0][R_PROT1] & s->regs[0][R_PROT2] & PROT_MON) {
            return false;
        }
        break;
    }

    *r = (*r & ~wmask) | (v & wmask);
    if (bank == 0) {
        return true;
    }

    switch (a) {
    case B1_VMON_CTL:
        *r &= ~(VMON_CTL_RESET_PROT | VMON_CTL_SYNC_RST);    /* read 0 */
        if (v & VMON_CTL_RESET_PROT) {
            /* Table 7-94 "Full device Reset", which clears PROT1/2 */
            tps389006_por(s);
            return true;
        }
        break;
    case B1_TI_CONTROL:
        if (v & TI_CONTROL_ENTER_BIST) {
            /*
             * HW-VERIFY(tps389006): a manual BIST (TI_CONTROL.ENTER_BIST) runs at once, keeps the register values, reports as the POR BIST does (TEST_INFO, INT_TEST per IEN_TEST, VMON_STAT.ST_BIST_C) and ENTER_BIST reads back 0; TI: SNVSBM4D Table 7-158 "1 = Enter BIST", 7.4.1 a configuration load from OTP after BIST, not said for the manual case; check: set IEN_TEST = 0x02 and a threshold, write TI_CONTROL = 0x82, read INT_TEST, the threshold and TI_CONTROL
             */
            *r &= ~TI_CONTROL_ENTER_BIST;
            tps389006_bist(s);
        }
        break;
    case B1_SEQ_REC_CTL: {
        /* Table 7-159: the ACKs act only with overwrite disabled */
        uint8_t misc = s->regs[1][B1_VMON_MISC];
        uint8_t ack = 0;

        if (!(misc & VMON_MISC_EN_TS_OW)) {
            ack |= v & REC_STAT_TS;
        }
        if (!(misc & VMON_MISC_EN_SEQ_OW)) {
            ack |= v & 0x0f;
        }
        s->regs[0][B0_SEQ_REC_STAT] &= ~ack;
        s->regs[0][B0_SEQ_OW_STAT] &= ~ack;
        *r &= SEQ_REC_CTL_SEQ;  /* REC_START and the ACK bits read 0 */
        if (v & SEQ_REC_CTL_START) {
            tps389006_seq_start(s, (v & SEQ_REC_CTL_SEQ) >> 5);
        }
        break;
    }
    }
    tps389006_update(s);
    return true;
}

/* CRC-8, x^8 + x^2 + x + 1 (7.3.3 Equation 1) */
static uint8_t tps389006_crc8(uint8_t crc, uint8_t b)
{
    crc ^= b;
    for (int i = 0; i < 8; i++) {
        crc = crc & 0x80 ? (crc << 1) ^ 0x07 : crc << 1;
    }
    return crc;
}

/* Table 7-3: F_PEC (and so NIRQ) only with REQ_PEC and IEN_CONTROL.PEC */
static void tps389006_pec_fault(TPS389006State *s)
{
    if ((s->regs[1][B1_VMON_MISC] & VMON_MISC_REQ_PEC) &&
        (s->regs[1][B1_IEN_CONTROL] & IEN_CONTROL_PEC)) {
        s->regs[0][B0_INT_CONTROL] |= INT_CONTROL_F_PEC;
        tps389006_update(s);
    }
}

/* End of a PEC write without its PEC byte (Table 7-3) */
static void tps389006_pec_missing(TPS389006State *s)
{
    if (!s->have_held) {
        return;
    }
    s->have_held = false;
    if (s->regs[1][B1_VMON_MISC] & VMON_MISC_REQ_PEC) {
        tps389006_pec_fault(s);
    } else {
        tps389006_write(s, s->ptr, s->held);
    }
}

static int tps389006_event(I2CSlave *i2c, enum i2c_event event)
{
    TPS389006State *s = TPS389006(i2c);

    switch (event) {
    case I2C_START_SEND:
    case I2C_START_SEND_ASYNC:
        tps389006_pec_missing(s);
        s->wr_count = 0;
        s->crc = tps389006_crc8(s->crc, i2c->address << 1);
        break;
    case I2C_START_RECV:
        tps389006_pec_missing(s);
        s->rd_count = 0;
        s->crc = tps389006_crc8(s->crc, (i2c->address << 1) | 1);
        break;
    case I2C_FINISH:
        tps389006_pec_missing(s);
        s->crc = 0;
        break;
    case I2C_NACK:
        break;
    }
    return 0;
}

static int tps389006_send(I2CSlave *i2c, uint8_t data)
{
    TPS389006State *s = TPS389006(i2c);
    bool ok;

    if (s->wr_count == 0) {
        s->ptr = data;
        s->crc = tps389006_crc8(s->crc, data);
        s->wr_count = 1;
        return 0;
    }
    if (!(s->regs[1][B1_VMON_MISC] & VMON_MISC_EN_PEC)) {
        s->crc = tps389006_crc8(s->crc, data);
        ok = tps389006_write(s, s->ptr, data);
        s->ptr++;
        s->wr_count = MIN(s->wr_count + 1, 2);
        return ok ? 0 : 1;
    }
    /*
     * HW-VERIFY(tps389006): with PEC on, a write carries one data byte and its PEC (Figure 7-8), further bytes are NACKed; a read returns one data byte, then the PEC, then 0xFF; TI: SNVSBM4D Figures 7-8/7-9 show single-byte transfers only; check: with EN_PEC set read two bytes from bank 0 0x30 and compare the second with CRC-8 of address/command/address+1/data
     */
    switch (s->wr_count) {
    case 1:
        s->held = data;
        s->have_held = true;
        s->crc = tps389006_crc8(s->crc, data);
        s->wr_count = 2;
        return 0;
    case 2:
        s->wr_count = 3;
        s->have_held = false;
        if (data != s->crc) {
            tps389006_pec_fault(s);
            return 1;
        }
        return tps389006_write(s, s->ptr, s->held) ? 0 : 1;
    default:
        return 1;
    }
}

static uint8_t tps389006_recv(I2CSlave *i2c)
{
    TPS389006State *s = TPS389006(i2c);
    uint8_t v;

    if (!(s->regs[1][B1_VMON_MISC] & VMON_MISC_EN_PEC)) {
        return tps389006_read(s, s->ptr++);
    }
    switch (s->rd_count) {
    case 0:
        v = tps389006_read(s, s->ptr);
        s->crc = tps389006_crc8(s->crc, v);
        s->rd_count = 1;
        return v;
    case 1:
        s->rd_count = 2;
        return s->crc;
    default:
        return 0xff;
    }
}

static void tps389006_set_act(void *opaque, int n, int level)
{
    TPS389006State *s = opaque;
    bool old = s->act;

    s->act = level;
    if (!old && s->act) {
        tps389006_amsk_start(s, s->regs[1][B1_AMSK_ON]);    /* ACT 0->1 */
        tps389006_seq_start(s, 0);
    } else if (old && !s->act) {
        s->amsk = 0;
        timer_del(s->amsk_timer);
        tps389006_seq_start(s, 1);
    }
    tps389006_update(s);
}

static void tps389006_set_sleep(void *opaque, int n, int level)
{
    TPS389006State *s = opaque;
    bool old = s->sleep;

    s->sleep = level;
    if (s->act && !old && s->sleep) {
        tps389006_amsk_start(s, s->regs[1][B1_AMSK_EXS]);   /* SLEEP 0->1 */
        tps389006_seq_start(s, 2);
    } else if (s->act && old && !s->sleep) {
        tps389006_seq_start(s, 3);                          /* SLEEP 1->0 */
    }
    tps389006_update(s);
}

static void tps389006_get_uv(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    uint32_t *uv = opaque;

    visit_type_uint32(v, name, uv, errp);
}

static void tps389006_set_uv(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    uint32_t *uv = opaque;
    uint32_t val;

    if (!visit_type_uint32(v, name, &val, errp)) {
        return;
    }
    *uv = val;
    if (DEVICE(obj)->realized) {
        tps389006_seq_track(TPS389006(obj));
        tps389006_update(TPS389006(obj));
    }
}

static void tps389006_get_temp(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    visit_type_int32(v, name, &TPS389006(obj)->temperature, errp);
}

static void tps389006_set_temp(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    TPS389006State *s = TPS389006(obj);
    int32_t t;

    if (!visit_type_int32(v, name, &t, errp)) {
        return;
    }
    s->temperature = t;
    if (t > TSD_RISE) {
        s->tsd_hot = true;
    } else if (t < TSD_FALL) {
        s->tsd_hot = false;
    }
    if (DEVICE(obj)->realized) {
        tps389006_update(s);
    }
}

static bool tps389006_get_nirq(Object *obj, Error **errp)
{
    return TPS389006(obj)->nirq_level;
}

/*
 * HW-VERIFY(tps389006): a QEMU system reset is a power-on reset of the part (registers, PROT1/2, BIST at POR); TI: SNVSBM4D 7.4.2 (power on), the board's supply of VDD is the board's; check: on the board reset the SoC with a register changed (i2c mw 0x30 0xf3 0x00) and read it back: TI's PDN (SLVUCI2) powers VDD from VDD_MCUIO_3V3, which a SoC-only reset leaves on, so the value would survive there
 */
static void tps389006_reset_hold(Object *obj, ResetType type)
{
    TPS389006State *s = TPS389006(obj);

    s->ptr = 0;
    s->wr_count = 0;
    s->rd_count = 0;
    s->have_held = false;
    s->crc = 0;
    tps389006_por(s);
    tps389006_set_nirq(s, true);
}

static void tps389006_realize(DeviceState *dev, Error **errp)
{
    TPS389006State *s = TPS389006(dev);
    uint8_t addr = I2C_SLAVE(dev)->address;

    /*
     * HW-VERIFY(tps389006): the board straps ADDR for 0x30 (5.36 kOhm) and the OTP's ADDR_NVM is the factory 0110b; TI: SNVSBM4D 6.5 (ADDR resistor table 0x30-0x37) and 7.5.1.80 ("ADDR_NVM has default value of 30"), SLVUCI2 Figure 2-4 does not give the strap; check: i2c probe on wkup_i2c0 and read 0xF9 (I2CADDR)
     */
    if (addr < 0x30 || addr > 0x37) {
        error_setg(errp, "tps389006: address 0x%02x is outside the "
                   "ADDR strap range 0x30-0x37", addr);
        return;
    }
    s->act = s->act_level;
    s->sleep = s->sleep_level;
}

static void tps389006_init(Object *obj)
{
    TPS389006State *s = TPS389006(obj);
    /*
     * HW-VERIFY(tps389006): the monitored rails default to the nominal voltages of TI's J784S4 PDN (MON1 VDD_CPU_AVS 0.8 V, MON2 VDD_CORE_0V8, MON3 VDA_PLL_1V8, MON4 VDA_PHY_1V8, MON5 VDD1_DDR_1V8, MON6 VDD_IO_3V3); TI: SLVUCI2 Figure 2-4 (SVS-A), the board's own rails are the board's; check: read bank 0 0x40-0x45 (MON_LVL) on the board with VRANGE_MULT set as the board's software sets it
     */
    static const uint32_t def_uv[NCH] = {
        800000, 800000, 1800000, 1800000, 1800000, 3300000,
    };

    for (int i = 0; i < NCH; i++) {
        g_autofree char *name = g_strdup_printf("mon%d-microvolt", i + 1);

        s->uv[i] = def_uv[i];
        object_property_add(obj, name, "uint32", &uint32_type_info,
                            tps389006_get_uv, tps389006_set_uv, NULL,
                            &s->uv[i]);
    }
    object_property_add_bool(obj, "nirq", tps389006_get_nirq, NULL);
    s->temperature = 25;
    object_property_add(obj, "temperature", "int32", &int32_type_info,
                        tps389006_get_temp, tps389006_set_temp, NULL, NULL);
    qdev_init_gpio_out_named(DEVICE(obj), &s->nirq, "nirq", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tps389006_set_act, "act", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tps389006_set_sleep, "sleep", 1);
    s->amsk_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps389006_amsk_timeout,
                                 s);
    for (int i = 0; i < NCH * 2; i++) {
        s->deb_timer[i] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                       tps389006_deb_timeout, s);
    }
    s->seq_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tps389006_seq_timeout, s);
}

static const VMStateDescription vmstate_tps389006 = {
    .name = TYPE_TPS389006,
    .version_id = 4,
    .minimum_version_id = 4,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TPS389006State),
        VMSTATE_UINT8_2DARRAY(regs, TPS389006State, 2, 256),
        VMSTATE_UINT8(ptr, TPS389006State),
        VMSTATE_UINT8(wr_count, TPS389006State),
        VMSTATE_UINT8(rd_count, TPS389006State),
        VMSTATE_UINT8(held, TPS389006State),
        VMSTATE_BOOL(have_held, TPS389006State),
        VMSTATE_UINT8(crc, TPS389006State),
        VMSTATE_UINT8(amsk, TPS389006State),
        VMSTATE_BOOL(act, TPS389006State),
        VMSTATE_BOOL(sleep, TPS389006State),
        VMSTATE_BOOL(failsafe, TPS389006State),
        VMSTATE_BOOL(bist_done, TPS389006State),
        VMSTATE_BOOL(nirq_level, TPS389006State),
        VMSTATE_UINT32_ARRAY(uv, TPS389006State, NCH),
        VMSTATE_TIMER_PTR(amsk_timer, TPS389006State),
        VMSTATE_UINT8(hf_raw, TPS389006State),
        VMSTATE_UINT8(hf_ovraw, TPS389006State),
        VMSTATE_UINT8(hf_deb, TPS389006State),
        VMSTATE_UINT8(hf_ovdeb, TPS389006State),
        VMSTATE_UINT8(lf_hold, TPS389006State),
        VMSTATE_UINT8(lf_ovhold, TPS389006State),
        VMSTATE_TIMER_PTR_ARRAY(deb_timer, TPS389006State, NCH * 2),
        VMSTATE_TIMER_PTR(seq_timer, TPS389006State),
        VMSTATE_INT64(seq_start_ns, TPS389006State),
        VMSTATE_INT64(sync_end_ns, TPS389006State),
        VMSTATE_UINT8(seq, TPS389006State),
        VMSTATE_UINT8(sync_count, TPS389006State),
        VMSTATE_UINT8(seq_tagged, TPS389006State),
        VMSTATE_UINT8(seq_above, TPS389006State),
        VMSTATE_UINT8_ARRAY(seq_read, TPS389006State, 4),
        VMSTATE_UINT16(ts_read, TPS389006State),
        VMSTATE_BOOL(seq_log_ok, TPS389006State),
        VMSTATE_BOOL(seq_ts_ok, TPS389006State),
        VMSTATE_INT32(temperature, TPS389006State),
        VMSTATE_BOOL(tsd_hot, TPS389006State),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * HW-VERIFY(tps389006): ACT and SLEEP are high (tied to the I/O supply) unless a board wire drives them, DEV_CFG.SOC_IF = 0 (3.3 V host interface); TI: SLVUCI2 Figure 2-4 ties ACT and nSLEEP to VDD_MCUIO_3V3, SNVSBM4D Table 9-3 gives a 3.3 V I2C pull-up for the orderables listed; check: read bank 0 0x30 (VMON_STAT bits 3:2) and 0xFA on the board
 */
static const Property tps389006_props[] = {
    DEFINE_PROP_BOOL("act-level", TPS389006State, act_level, true),
    DEFINE_PROP_BOOL("sleep-level", TPS389006State, sleep_level, true),
    DEFINE_PROP_BOOL("bist-fail", TPS389006State, bist_fail, false),
    DEFINE_PROP_BOOL("soc-if", TPS389006State, soc_if, false),
};

static void tps389006_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->desc = "TI TPS389006-Q1 multichannel voltage supervisor";
    dc->realize = tps389006_realize;
    dc->vmsd = &vmstate_tps389006;
    device_class_set_props(dc, tps389006_props);
    k->event = tps389006_event;
    k->recv = tps389006_recv;
    k->send = tps389006_send;
    rc->phases.hold = tps389006_reset_hold;
}

static const TypeInfo tps389006_info = {
    .name = TYPE_TPS389006,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(TPS389006State),
    .instance_init = tps389006_init,
    .class_init = tps389006_class_init,
};

static void tps389006_register_types(void)
{
    type_register_static(&tps389006_info);
}

type_init(tps389006_register_types)
