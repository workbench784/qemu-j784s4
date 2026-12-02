/*
 * Epson RA8000CE real-time clock, I2C interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * An I2C device (-device ra8000ce,bus=,address=0x32) from Epson's
 * RA4000CE/RA8000CE application manual ETM64E-03 (rev. 02, 5 Aug 2022):
 * 3.1.2 (I2C access), 3.2 (clock and calendar), 4.1/4.2 (registers). No
 * code taken from another model; the time keeping follows hw/rtc/rx6110.c
 * and hw/misc/tps6594.c (rtc_clock plus an offset, in ns).
 *
 * Bus (3.1.2): an I2C write's first byte is the 8-bit register address
 * {bank, address in bank}; each data byte read or written increments only
 * the low 4 bits (0xF wraps to 0x0 in the same bank). The address is kept
 * between transfers: a read with no address byte goes on from the last one.
 * The 1 s bus timeout is not modelled.
 *
 * Clock (3.2, 4.2): one 1/1024 s prescaler (SUBSEC, 0x10/0x11) feeds the
 * BCD calendar (SEC..YEAR 0x00-0x06, mirrored at 0x12-0x18; 24 h, years
 * 00-99 = 2000-2099, every fourth year a leap year as in this range) and
 * the 33-bit binary second counter (SEC_BIN0-4 at 0x12-0x16 when
 * CNTSEL.ACCBCD = 0). They count QEMU's RTC time (rtc_clock, so -rtc
 * base= and clock= apply) plus an offset while TSTP_INTE.STOP is 0; STOP
 * freezes all of them; CNTSEL.BCDCNTEN/BINCNTEN freeze one counter. The
 * counters are latched at the start of each transfer, so a burst read is
 * consistent; counter registers written in a transfer take effect at its
 * end. Writing SEC (0x00) zeroes the sub-second; writing SEC_MIR (0x12)
 * keeps it. In BIN mode SEC..YEAR read 0 and ignore writes.
 *
 * Flags: INTF (0x0E, mirrored at 0x1E, 0x3E, 0x45) PORF, OSCSTPF, UF, TF,
 * AF, VLF, VTMPLF are cleared by writing 0, unchanged by writing 1; EVF is
 * not cleared by a write (it follows BUF_INTF/EVNT_INTF, all 0 here); at
 * 0x45 VLF is read-only. BUF_INTF.RSTOF and the EVNT_INTF flags are
 * write-0-to-clear. Mirrors: TCTL at 0x1D/0x3D, TSTP_INTE at 0x3F, the
 * minute/hour/week-day alarms at 0x31-0x33, WTCNT at 0x3A-0x3C.
 *
 * Time update interrupt (3.5, Table 3.9): at each carry of the counter
 * that UPDISEL.USEL1:TCTL.USEL0 select (00 second, 01 minute, 10 hour,
 * 11 none) INTF.UF is set; with TSTP_INTE.UIE 1 /INT goes low and returns
 * to Hi-Z after tRTN1 (7.812 ms), or at once when UF or UIE is written 0.
 * UF stays set until written 0.
 * Alarm (3.6): each second the counters reach, AF is set when every alarm
 * field whose X*AE bit is 0 matches: ALM_SEC (0x30), ALM_MIN, ALM_HOUR,
 * and ALM_WEEKDAY as a day-of-week mask (TCTL.WADA 0) or a BCD day
 * (WADA 1); all X*AE 1 match every second. /INT is low while AF and AIE
 * are both 1 (Figure 3.20).
 * Neither works while STOP is 1 or CNTSEL.BCDCNTEN is 0 (3.5.1, 3.6.1
 * notes); a counter write (time set) raises no event for the jump.
 * Wakeup timer (3.7.2): from TCTL.TE 1 it counts the 1024 Hz, 64 Hz, 1 Hz
 * or 1/60 Hz clock (TCTL.TSEL), down from the WTCNT preset
 * (WTICFG.UPDOWNMOD 0) or up from 1 (1), reloading at 0 or past the
 * preset; each reload sets TF and, with TIE 1 and WTICFG.WTIOUT 0, drives
 * /INT low for tRTN2 (488 us at 1024 Hz, else 7.812 ms), or until TF, TIE
 * or TE is written 0 when WTICFG.WTONETIM is 1. With TE 1 WTCNT reads the
 * counter, latched at the transfer's start; with TE 0 the preset. STOP
 * stops it but at 1024 Hz; WTCTL.WTSTOP suspends it unless WTSTOPCTL is
 * 1, and then WTMODSEL 1 stops it (the part is always in Normal mode
 * here: no /RST); WTCTL.WTRST reloads it without an interrupt, in
 * count-down only inside the WTRSTWIN window. A preset of 0 never counts
 * (WTCNT reads 1). The first count comes one source period after TE 1.
 * /INT: GPIO out "int-b" (1 = Hi-Z, pulled up; 0 = low).
 *
 * Stored only (STUB): the event inputs and EVF/EIE, the EVIN2 pin as the
 * wakeup timer's clock (TSEL2: it never counts) or reset, time stamp
 * capture, FOUT/SOUT (with WTIOUT 1 TF sets, no pin moves), digital
 * trimming, the sub-second offset (OFSEN; OFSFIN reads 1), temperature
 * compensation. Enabling EIE, WTICFG.TSEL2 or WTIOUT is LOG_UNIMP. Banks 6/7 (0x60-0x7C) are the time stamp buffer:
 * written only with BUF1_CFG2.SRAMMOD = 1 (SRAM mode), read in both modes.
 * The leap second (0x60 written to SEC_MIR) is not modelled: it is taken
 * as the next minute's 00 s.
 *
 * Backup cell (a BR-1225 coin cell on a TDA4VP88 board): property battery-ok. On (default):
 * at the first power-up the flags read 0 and the calendar runs at QEMU's
 * RTC time, as if the cell had kept it while the board was off. Off: a
 * power-on reset: INTF reads PORF, OSCSTPF, VLF, VTMPLF = 1 and the clock
 * runs from 2000-01-01 00:00:00 (a Saturday). A machine reset
 * (system_reset) keeps everything: the chip is battery backed.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bcd.h"
#include "qemu/cutils.h"
#include "qemu/timer.h"
#include "hw/i2c/i2c.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/rtc/ra8000ce.h"
#include "migration/vmstate.h"
#include "system/rtc.h"
#include "system/system.h"
#include "qom/object.h"

#define RA_NREGS            0x80

#define R_SEC               0x00
#define R_WEEK              0x03
#define R_YEAR              0x06
#define R_ALM_MIN           0x07
#define R_ALM_HOUR          0x08
#define R_ALM_WEEK          0x09
#define R_WTCNT_L           0x0a
#define R_WTCNT_H           0x0c
#define R_TCTL              0x0d
#define R_INTF              0x0e
#define R_TSTP_INTE         0x0f
#define R_SUBSEC_L          0x10
#define R_SUBSEC_H          0x11
#define R_SEC_MIR           0x12
#define R_SEC_BIN4          0x16
#define R_YEAR_MIR          0x18
#define R_OFS_SUBSEC_L      0x1a
#define R_TCTL_MIR1         0x1d
#define R_INTF_MIR1         0x1e
#define R_CNTSEL            0x1f
#define R_BUF1_CFG2         0x29
#define R_ALM_SEC           0x30
#define R_ALM_MIN_MIR       0x31
#define R_ALM_WEEK_MIR      0x33
#define R_UPDISEL           0x34
#define R_WTICFG            0x38
#define R_WTCTL             0x39
#define R_WTCNT_L_MIR       0x3a
#define R_WTCNT_H_MIR       0x3c
#define R_TCTL_MIR3         0x3d
#define R_INTF_MIR3         0x3e
#define R_TSTP_INTE_MIR     0x3f
#define R_INTF_MIR4         0x45
#define R_SRAM_FIRST        0x60
#define R_SRAM_LAST         0x7c

#define TCTL_USEL0          BIT(5)
#define TCTL_TE             BIT(4)
#define TCTL_WADA           BIT(3)
#define TCTL_TSEL           0x03
#define UPDISEL_USEL1       BIT(1)
#define INTF_UF             BIT(5)
#define INTF_AF             BIT(3)
#define INTF_TF             BIT(4)
#define INTF_VLF            BIT(1)
#define INTF_EVF            BIT(2)
#define INTF_POR            0xc3        /* PORF OSCSTPF VLF VTMPLF */
#define INTE_STOP           BIT(0)
#define INTE_UIE            BIT(5)
#define INTE_AIE            BIT(3)
#define INTE_TIE            BIT(4)
#define INTE_UNIMP          0x04        /* EIE */
#define WTICFG_UPDOWNMOD    BIT(0)
#define WTICFG_WTIOUT       BIT(1)
#define WTICFG_TSEL2        BIT(2)
#define WTICFG_WTONETIM     BIT(3)
#define WTCTL_WTSTOP        BIT(0)
#define WTCTL_WTSTOPCTL     BIT(2)
#define WTCTL_WTMODSEL      BIT(3)
#define WTCTL_WTRSTWIN(v)   (((v) >> 4) & 3)
#define WTCTL_WTRST         BIT(7)
#define ALM_X               BIT(7)      /* X*AE: field left out */
#define OFS_OFSEN           BIT(0)
#define CNTSEL_BCDCNTEN     BIT(0)
#define CNTSEL_BINCNTEN     BIT(1)
#define CNTSEL_ACCBCD       BIT(2)
#define BUF1_CFG2_SRAMMOD   BIT(6)

#define RA_NS               NANOSECONDS_PER_SECOND
#define RA_TIME_REGS        (R_YEAR - R_SEC + 1)
#define RA_BIN_REGS         5
#define RA_BIN_MASK         ((INT64_C(1) << 33) - 1)
#define RA_EPOCH_2000       INT64_C(946684800)  /* 2000-01-01 00:00:00 */
#define RA_TRTN1_NS         INT64_C(7812000)    /* /INT auto-return, 3.5.2 */
#define RA_TRTN2_1024_NS    INT64_C(488000)     /* at 1024 Hz, Table 3.10 */
#define RA_CATCHUP_MAX      (2 * 86400)         /* seconds walked at most */

OBJECT_DECLARE_SIMPLE_TYPE(RA8000CEState, RA8000CE)

struct RA8000CEState {
    I2CSlave parent_obj;

    uint8_t regs[RA_NREGS];     /* the stored registers, at canonical address */
    uint8_t tregs[RA_TIME_REGS];    /* BCD calendar, latched or written */
    uint8_t bin[RA_BIN_REGS];   /* SEC_BIN0-4, latched or written */
    uint8_t subsec[2];          /* SUBSEC_L, SUBSEC_H, latched or written */
    uint8_t ptr;
    bool addr_byte;             /* the next byte written is the address */
    bool bcd_dirty, bin_dirty, subsec_dirty, sec_reset;
    bool powered;               /* first power-up done (battery keeps it) */
    int64_t pre_off;            /* prescaler ns = rtc_clock ns + pre_off */
    int64_t pre_frozen;         /* prescaler ns while STOP is 1 */
    int64_t bcd_delta;          /* BCD seconds = prescaler seconds + delta */
    int64_t bcd_frozen;         /* BCD seconds while BCDCNTEN is 0 */
    int64_t bin_delta;
    int64_t bin_frozen;
    uint8_t wday_offset;
    int64_t last_secs;          /* BCD second the events were checked for */
    bool uf_irq;                /* /INT low from a time update (tRTN1) */
    QEMUTimer *sec_timer;       /* each prescaler second carry */
    QEMUTimer *uf_release;      /* tRTN1 */
    bool tf_irq;                /* /INT low from the wakeup timer */
    QEMUTimer *wt_timer;        /* the wakeup timer's next reload */
    QEMUTimer *tf_release;      /* tRTN2 */
    bool wt_counting;
    uint8_t wt_tsel;            /* TCTL.TSEL while counting */
    int64_t wt_origin;          /* rtc_clock ns of wt_base's count */
    uint32_t wt_base;           /* counts (mod the preset) at wt_origin */
    uint8_t wtcnt[3];           /* the counter, latched */
    qemu_irq int_b;
    bool battery_ok;            /* property */
};

typedef struct RA8000CEReg {
    bool valid;
    uint8_t reset;
    uint8_t wmask;              /* bits a write stores */
    uint8_t w0c;                /* bits a write of 0 clears */
} RA8000CEReg;

#define REG(a, r, w)    [a] = { true, r, w, 0 }
#define FLAGS(a, r, c)  [a] = { true, r, 0, c }

/*
 * 4.1/4.2, the canonical addresses; reset = "Initial value" with each
 * undefined bit ("x") taken as 0.
 */
static const RA8000CEReg ra8000ce_regs[RA_NREGS] = {
    REG(0x00, 0x00, 0x7f), REG(0x01, 0x00, 0x7f), REG(0x02, 0x00, 0x3f),
    REG(0x03, 0x00, 0x7f), REG(0x04, 0x00, 0x3f), REG(0x05, 0x00, 0x1f),
    REG(0x06, 0x00, 0xff),
    REG(0x07, 0x80, 0xff), REG(0x08, 0x80, 0xff), REG(0x09, 0x80, 0xff),
    REG(0x0a, 0x01, 0xff), REG(0x0b, 0x00, 0xff), REG(0x0c, 0x00, 0xff),
    REG(0x0d, 0x02, 0xfb),
    FLAGS(0x0e, INTF_POR, 0xfb),
    REG(0x0f, 0x40, 0xfd),
    REG(0x10, 0x00, 0xc0), REG(0x11, 0x00, 0xff),
    REG(0x12, 0x00, 0x7f), REG(0x13, 0x00, 0x7f), REG(0x14, 0x00, 0x3f),
    REG(0x15, 0x00, 0x7f), REG(0x16, 0x00, 0x3f), REG(0x17, 0x00, 0x1f),
    REG(0x18, 0x00, 0xff),
    REG(0x19, 0x00, 0xff), REG(0x1a, 0x02, 0xf8),
    REG(0x1b, 0x00, 0xff), REG(0x1c, 0x00, 0x81),
    REG(0x1f, 0x07, 0x07),
    REG(0x20, 0x00, 0x1b), REG(0x21, 0x08, 0x1f), REG(0x22, 0x00, 0x3f),
    REG(0x23, 0x08, 0x1f), REG(0x24, 0x00, 0x3f),
    REG(0x27, 0x00, 0xc7), REG(0x28, 0x40, 0x00), REG(0x29, 0x00, 0x40),
    REG(0x30, 0x00, 0xff), REG(0x34, 0x00, 0x02),
    REG(0x38, 0x00, 0xff), REG(0x39, 0x00, 0x7d),
    REG(0x41, 0x00, 0x91), REG(0x42, 0x00, 0xff), REG(0x43, 0x00, 0x75),
    REG(0x44, 0x00, 0x15),
    FLAGS(0x46, 0x10, 0x10), FLAGS(0x47, 0x00, 0x75),
    REG(0x51, 0x00, 0x00), REG(0x52, 0x00, 0x00), REG(0x54, 0x00, 0x00),
    REG(0x55, 0x00, 0xcf),
};

static const uint8_t ra8000ce_bin_mask[RA_BIN_REGS] = {
    0xff, 0xff, 0xff, 0xff, 0x01,
};

/* The mirror addresses to the register they mirror (4.1). */
static uint8_t ra8000ce_canon(uint8_t a)
{
    switch (a) {
    case R_TCTL_MIR1:
    case R_TCTL_MIR3:
        return R_TCTL;
    case R_INTF_MIR1:
    case R_INTF_MIR3:
    case R_INTF_MIR4:
        return R_INTF;
    case R_TSTP_INTE_MIR:
        return R_TSTP_INTE;
    case R_ALM_MIN_MIR ... R_ALM_WEEK_MIR:
        return a - R_ALM_MIN_MIR + R_ALM_MIN;
    case R_WTCNT_L_MIR ... R_WTCNT_H_MIR:
        return a - R_WTCNT_L_MIR + R_WTCNT_L;
    default:
        return a;
    }
}

static bool ra8000ce_valid(uint8_t a)
{
    if (a >= R_SRAM_FIRST && a <= R_SRAM_LAST) {
        return true;
    }
    return a < RA_NREGS && ra8000ce_regs[ra8000ce_canon(a)].valid;
}

static bool ra8000ce_accbcd(RA8000CEState *s)
{
    return s->regs[R_CNTSEL] & CNTSEL_ACCBCD;
}

/* -- time keeping */

static int64_t ra8000ce_clk(void)
{
    return qemu_clock_get_ns(rtc_clock);
}

static bool ra8000ce_stopped(RA8000CEState *s)
{
    return s->regs[R_TSTP_INTE] & INTE_STOP;
}

/* The prescaler: calendar ns since 1970 (UTC), frozen while STOP is 1 */
static int64_t ra8000ce_pre(RA8000CEState *s)
{
    return ra8000ce_stopped(s) ? s->pre_frozen : ra8000ce_clk() + s->pre_off;
}

static void ra8000ce_set_pre(RA8000CEState *s, int64_t ns)
{
    if (ra8000ce_stopped(s)) {
        s->pre_frozen = ns;
    } else {
        s->pre_off = ns - ra8000ce_clk();
    }
}

static int64_t ra8000ce_bcd_secs(RA8000CEState *s, int64_t pre_secs)
{
    return (s->regs[R_CNTSEL] & CNTSEL_BCDCNTEN) ?
           pre_secs + s->bcd_delta : s->bcd_frozen;
}

static int64_t ra8000ce_bin_secs(RA8000CEState *s, int64_t pre_secs)
{
    return ((s->regs[R_CNTSEL] & CNTSEL_BINCNTEN) ?
            pre_secs + s->bin_delta : s->bin_frozen) & RA_BIN_MASK;
}

static void ra8000ce_set_bcd(RA8000CEState *s, int64_t pre_secs, int64_t secs)
{
    if (s->regs[R_CNTSEL] & CNTSEL_BCDCNTEN) {
        s->bcd_delta = secs - pre_secs;
    } else {
        s->bcd_frozen = secs;
    }
}

static void ra8000ce_set_bin(RA8000CEState *s, int64_t pre_secs, int64_t secs)
{
    secs &= RA_BIN_MASK;
    if (s->regs[R_CNTSEL] & CNTSEL_BINCNTEN) {
        s->bin_delta = secs - pre_secs;
    } else {
        s->bin_frozen = secs;
    }
}

static uint32_t ra8000ce_wt_value(RA8000CEState *s);

/* Copies the counters into the latches not written in this transfer. */
static void ra8000ce_latch(RA8000CEState *s)
{
    int64_t pre = ra8000ce_pre(s);
    int64_t pre_secs = pre / RA_NS;

    if (!s->subsec_dirty) {
        uint32_t sub = (pre % RA_NS) * 1024 / RA_NS;

        s->subsec[0] = (sub & 3) << 6;
        s->subsec[1] = sub >> 2;
    }
    if (!s->bcd_dirty) {
        time_t t = ra8000ce_bcd_secs(s, pre_secs);
        struct tm tm;

        gmtime_r(&t, &tm);
        s->tregs[0] = to_bcd(tm.tm_sec);
        s->tregs[1] = to_bcd(tm.tm_min);
        s->tregs[2] = to_bcd(tm.tm_hour);
        s->tregs[3] = 1 << ((tm.tm_wday + s->wday_offset) % 7);
        s->tregs[4] = to_bcd(tm.tm_mday);
        s->tregs[5] = to_bcd(tm.tm_mon + 1);
        s->tregs[6] = to_bcd(tm.tm_year % 100);
    }
    if (!s->bin_dirty) {
        int64_t v = ra8000ce_bin_secs(s, pre_secs);

        for (int i = 0; i < RA_BIN_REGS; i++) {
            s->bin[i] = (v >> (8 * i)) & ra8000ce_bin_mask[i];
        }
    }
    if (s->regs[R_TCTL] & TCTL_TE) {
        uint32_t v = ra8000ce_wt_value(s);

        for (int i = 0; i < 3; i++) {
            s->wtcnt[i] = v >> (8 * i);
        }
    }
}

/* The BCD calendar registers as seconds since 1970; sets wday_offset. */
static int64_t ra8000ce_tregs_secs(RA8000CEState *s)
{
    struct tm tm = { 0 }, now;
    uint8_t week = s->tregs[3] & 0x7f;
    time_t t;
    int wday;

    tm.tm_sec = from_bcd(s->tregs[0] & 0x7f);
    tm.tm_min = from_bcd(s->tregs[1] & 0x7f);
    tm.tm_hour = from_bcd(s->tregs[2] & 0x3f);
    tm.tm_mday = from_bcd(s->tregs[4] & 0x3f);
    tm.tm_mon = from_bcd(s->tregs[5] & 0x1f) - 1;
    tm.tm_year = from_bcd(s->tregs[6]) + 100;
    if (!week || (week & (week - 1))) {
        qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: WEEKDAY 0x%02x is not one "
                      "bit\n", s->tregs[3]);
    }
    wday = week ? ctz32(week) : 0;
    t = mktimegm(&tm);
    gmtime_r(&t, &now);
    s->wday_offset = (wday - now.tm_wday + 7) % 7;
    return t;
}

/* -- interrupts (3.5, 3.6) */

static bool ra8000ce_counting(RA8000CEState *s)
{
    return !ra8000ce_stopped(s) && (s->regs[R_CNTSEL] & CNTSEL_BCDCNTEN);
}

/* Figures 3.17, 3.20: /INT low from an enabled alarm or update event */
static void ra8000ce_update_int(RA8000CEState *s)
{
    uint8_t inte = s->regs[R_TSTP_INTE], intf = s->regs[R_INTF];
    bool low = ((intf & INTF_AF) && (inte & INTE_AIE)) ||
               (s->uf_irq && (intf & INTF_UF) && (inte & INTE_UIE)) ||
               s->tf_irq;

    qemu_set_irq(s->int_b, !low);
}

static bool ra8000ce_alarm_match(RA8000CEState *s, int64_t t)
{
    time_t tt = t;
    struct tm tm;
    uint8_t sec = s->regs[R_ALM_SEC], min = s->regs[R_ALM_MIN];
    uint8_t hour = s->regs[R_ALM_HOUR], week = s->regs[R_ALM_WEEK];

    gmtime_r(&tt, &tm);
    if (!(sec & ALM_X) && (sec & 0x7f) != to_bcd(tm.tm_sec)) {
        return false;
    }
    if (!(min & ALM_X) && (min & 0x7f) != to_bcd(tm.tm_min)) {
        return false;
    }
    if (!(hour & ALM_X) && (hour & 0x3f) != to_bcd(tm.tm_hour)) {
        return false;
    }
    if (!(week & ALM_X)) {
        if (s->regs[R_TCTL] & TCTL_WADA) {
            return (week & 0x3f) == to_bcd(tm.tm_mday);
        }
        return week & (1 << ((tm.tm_wday + s->wday_offset) % 7));
    }
    return true;
}

/* Table 3.9: the counter whose carry sets UF; 0 = none */
static int ra8000ce_update_period(RA8000CEState *s)
{
    static const int period[4] = { 1, 60, 3600, 0 };

    return period[((s->regs[R_UPDISEL] & UPDISEL_USEL1) ? 2 : 0) |
                  ((s->regs[R_TCTL] & TCTL_USEL0) ? 1 : 0)];
}

/* The events of BCD second @t, which the counters have just reached. */
static void ra8000ce_second(RA8000CEState *s, int64_t t, bool last)
{
    int p = ra8000ce_update_period(s);

    if (p && t % p == 0) {
        s->regs[R_INTF] |= INTF_UF;
        if (last && (s->regs[R_TSTP_INTE] & INTE_UIE)) {
            s->uf_irq = true;
            timer_mod(s->uf_release, qemu_clock_get_ns(rtc_clock) +
                      RA_TRTN1_NS);
        }
    }
    if (ra8000ce_alarm_match(s, t)) {
        s->regs[R_INTF] |= INTF_AF;
    }
}

static void ra8000ce_arm(RA8000CEState *s)
{
    int64_t pre;

    if (!ra8000ce_counting(s)) {
        timer_del(s->sec_timer);
        return;
    }
    pre = ra8000ce_pre(s);
    timer_mod(s->sec_timer, (pre / RA_NS + 1) * RA_NS - s->pre_off);
}

/* The seconds reached since the last check, then the next carry. */
static void ra8000ce_catch_up(RA8000CEState *s)
{
    int64_t now, t;

    if (ra8000ce_counting(s)) {
        now = ra8000ce_bcd_secs(s, ra8000ce_pre(s) / RA_NS);
        t = s->last_secs;
        if (now > t) {
            /* a host clock jump: only the latest seconds are walked */
            t = MAX(t, now - RA_CATCHUP_MAX);
            while (t < now) {
                t++;
                ra8000ce_second(s, t, t == now);
            }
        }
        s->last_secs = now;
    }
    ra8000ce_arm(s);
    ra8000ce_update_int(s);
}

/* After a counter write, STOP or BCDCNTEN: no event for the change. */
static void ra8000ce_resync(RA8000CEState *s)
{
    s->last_secs = ra8000ce_bcd_secs(s, ra8000ce_pre(s) / RA_NS);
    ra8000ce_arm(s);
    ra8000ce_update_int(s);
}

static void ra8000ce_sec_cb(void *opaque)
{
    ra8000ce_catch_up(opaque);
}

static void ra8000ce_uf_release(void *opaque)
{
    RA8000CEState *s = opaque;

    s->uf_irq = false;
    ra8000ce_update_int(s);
}

static void ra8000ce_tf_release(void *opaque)
{
    RA8000CEState *s = opaque;

    s->tf_irq = false;
    ra8000ce_update_int(s);
}

/* -- the wakeup timer (3.7.2) */

/* Table 3.10: the source clock as num/den Hz */
static const struct {
    uint32_t num, den;
} ra8000ce_wt_hz[4] = { { 1024, 1 }, { 64, 1 }, { 1, 1 }, { 1, 60 } };

static uint32_t ra8000ce_wt_preset(RA8000CEState *s)
{
    return s->regs[R_WTCNT_L] | (s->regs[R_WTCNT_L + 1] << 8) |
           (s->regs[R_WTCNT_H] << 16);
}

/* Table 3.13, with the part always in Normal mode (no /RST here) */
static bool ra8000ce_wt_runs(RA8000CEState *s)
{
    uint8_t ctl = s->regs[R_WTCTL];

    if (!(s->regs[R_TCTL] & TCTL_TE) || !ra8000ce_wt_preset(s) ||
        (s->regs[R_WTICFG] & WTICFG_TSEL2)) {
        return false;
    }
    if (ra8000ce_stopped(s) && (s->regs[R_TCTL] & TCTL_TSEL)) {
        return false;           /* STOP stops it but at 1024 Hz */
    }
    return (ctl & WTCTL_WTSTOPCTL) ? !(ctl & WTCTL_WTMODSEL) :
                                     !(ctl & WTCTL_WTSTOP);
}

/* Source clock counts in @ns since wt_origin */
static uint64_t ra8000ce_wt_ticks(RA8000CEState *s, int64_t ns)
{
    return ns <= 0 ? 0 : (uint64_t)ns * ra8000ce_wt_hz[s->wt_tsel].num /
                         ((uint64_t)RA_NS * ra8000ce_wt_hz[s->wt_tsel].den);
}

/* The ns from wt_origin to count @k */
static int64_t ra8000ce_wt_ns(RA8000CEState *s, uint64_t k)
{
    uint64_t num = ra8000ce_wt_hz[s->wt_tsel].num;

    return (k * RA_NS * ra8000ce_wt_hz[s->wt_tsel].den + num - 1) / num;
}

/* Counts since TE 1 (or the last WTRST), modulo the preset */
static uint32_t ra8000ce_wt_count(RA8000CEState *s)
{
    uint32_t p = ra8000ce_wt_preset(s);
    uint64_t n = s->wt_base;

    if (s->wt_counting) {
        n += ra8000ce_wt_ticks(s, ra8000ce_clk() - s->wt_origin);
    }
    return p ? n % p : 0;
}

/* The counter: down from the preset, or up from 1 */
static uint32_t ra8000ce_wt_value(RA8000CEState *s)
{
    uint32_t p = ra8000ce_wt_preset(s);
    uint32_t m = ra8000ce_wt_count(s);

    if (!p) {
        return 1;               /* a preset of 0 never counts; reads 1 */
    }
    return (s->regs[R_WTICFG] & WTICFG_UPDOWNMOD) ? 1 + m : p - m;
}

/* Folds the counts so far into wt_base, wt_origin to the last count. */
static void ra8000ce_wt_fold(RA8000CEState *s)
{
    uint32_t p = ra8000ce_wt_preset(s);
    uint64_t k;

    if (!s->wt_counting) {
        return;
    }
    k = ra8000ce_wt_ticks(s, ra8000ce_clk() - s->wt_origin);
    s->wt_origin += ra8000ce_wt_ns(s, k);
    s->wt_base = p ? (s->wt_base + k) % p : 0;
}

static void ra8000ce_wt_arm(RA8000CEState *s)
{
    uint32_t p = ra8000ce_wt_preset(s);

    if (!s->wt_counting || !p) {
        timer_del(s->wt_timer);
        return;
    }
    s->wt_base %= p;            /* a preset written while counting */
    timer_mod(s->wt_timer, s->wt_origin + ra8000ce_wt_ns(s, p - s->wt_base));
}

/* Starts or stops the counting as the control bits now say. */
static void ra8000ce_wt_sync(RA8000CEState *s)
{
    bool run = ra8000ce_wt_runs(s);
    uint8_t tsel = s->regs[R_TCTL] & TCTL_TSEL;

    if (s->wt_counting && (!run || tsel != s->wt_tsel)) {
        ra8000ce_wt_fold(s);
        s->wt_counting = false;
    }
    if (!s->wt_counting && run) {
        /* HW-VERIFY(board): the first wakeup timer count comes one source period after TCTL.TE 1 (or after WTSTOP 0); Epson: ETM64E-03 3.7.2 says counting starts asynchronously, up to one source period late (Figure 3.24); check: on a TDA4VP88 board set WTCNT 1, 1 Hz, TE 1 and time TF against SUBSEC */
        s->wt_counting = true;
        s->wt_tsel = tsel;
        s->wt_origin = ra8000ce_clk();
    }
    ra8000ce_wt_arm(s);
}

/* A reload ("Wakeup Timer Interrupt"): TF, and /INT for tRTN2 */
static void ra8000ce_wt_cb(void *opaque)
{
    RA8000CEState *s = opaque;
    uint8_t cfg = s->regs[R_WTICFG];

    ra8000ce_wt_fold(s);
    s->regs[R_INTF] |= INTF_TF;
    if ((s->regs[R_TSTP_INTE] & INTE_TIE) && !(cfg & WTICFG_WTIOUT)) {
        s->tf_irq = true;
        if (cfg & WTICFG_WTONETIM) {
            timer_del(s->tf_release);
        } else {
            timer_mod(s->tf_release, ra8000ce_clk() +
                      (s->wt_tsel ? RA_TRTN1_NS : RA_TRTN2_1024_NS));
        }
    }
    ra8000ce_update_int(s);
    ra8000ce_wt_arm(s);
}

/* WTCTL.WTRST ("Resetting Counter"): reload, no interrupt */
static void ra8000ce_wt_reset(RA8000CEState *s)
{
    static const uint32_t win[4] = { 0, 2, 16, 64 };
    uint32_t w = win[WTCTL_WTRSTWIN(s->regs[R_WTCTL])];

    if (!(s->regs[R_TCTL] & TCTL_TE)) {
        return;
    }
    if (w && !(s->regs[R_WTICFG] & WTICFG_UPDOWNMOD) &&
        ra8000ce_wt_value(s) > w) {
        return;                 /* outside the reset window (Table 3.14) */
    }
    s->wt_base = 0;
    s->wt_origin = ra8000ce_clk();
}

/* The counter registers written in a transfer take effect at its end. */
static void ra8000ce_apply(RA8000CEState *s)
{
    int64_t pre = ra8000ce_pre(s);
    int64_t pre_secs = pre / RA_NS;
    int64_t frac = pre % RA_NS;

    if (s->subsec_dirty) {
        uint32_t sub = (s->subsec[1] << 2) | (s->subsec[0] >> 6);

        frac = (int64_t)sub * RA_NS / 1024;
    }
    if (s->sec_reset) {
        frac = 0;
    }
    if (s->subsec_dirty || s->sec_reset) {
        ra8000ce_set_pre(s, pre_secs * RA_NS + frac);
    }
    if (s->bcd_dirty) {
        ra8000ce_set_bcd(s, pre_secs, ra8000ce_tregs_secs(s));
    }
    if (s->bin_dirty) {
        int64_t v = 0;

        for (int i = 0; i < RA_BIN_REGS; i++) {
            v |= (int64_t)(s->bin[i] & ra8000ce_bin_mask[i]) << (8 * i);
        }
        ra8000ce_set_bin(s, pre_secs, v);
    }
    if (s->bcd_dirty || s->subsec_dirty || s->sec_reset) {
        ra8000ce_resync(s);
    }
    s->bcd_dirty = s->bin_dirty = s->subsec_dirty = s->sec_reset = false;
}

/* -- registers */

static uint8_t ra8000ce_read(RA8000CEState *s, uint8_t a)
{
    uint8_t c;

    if (!ra8000ce_valid(a)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: read of unlisted register "
                      "0x%02x\n", a);
        return 0;
    }
    if (a >= R_SRAM_FIRST) {
        return s->regs[a];
    }
    c = ra8000ce_canon(a);
    switch (c) {
    case R_SEC ... R_YEAR:
        return ra8000ce_accbcd(s) ? s->tregs[c - R_SEC] : 0;
    case R_SUBSEC_L:
    case R_SUBSEC_H:
        return s->subsec[c - R_SUBSEC_L];
    case R_SEC_MIR ... R_YEAR_MIR:
        if (ra8000ce_accbcd(s)) {
            return s->tregs[c - R_SEC_MIR];
        }
        return c <= R_SEC_BIN4 ? s->bin[c - R_SEC_MIR] : 0;
    case R_WTCNT_L ... R_WTCNT_H:
        if (s->regs[R_TCTL] & TCTL_TE) {
            return s->wtcnt[c - R_WTCNT_L];     /* the counter, latched */
        }
        if (c != R_WTCNT_L) {
            return s->regs[c];
        }
        /* a preset of 0x000000 reads 0x000001 (4.2) */
        if (!s->regs[R_WTCNT_L] && !s->regs[R_WTCNT_L + 1] &&
            !s->regs[R_WTCNT_H]) {
            return 1;
        }
        return s->regs[c];
    default:
        return s->regs[c];
    }
}

static void ra8000ce_write_cntsel(RA8000CEState *s, uint8_t val)
{
    int64_t pre_secs = ra8000ce_pre(s) / RA_NS;
    uint8_t old = s->regs[R_CNTSEL];
    int64_t bcd = ra8000ce_bcd_secs(s, pre_secs);
    int64_t bin = ra8000ce_bin_secs(s, pre_secs);

    s->regs[R_CNTSEL] = val & ra8000ce_regs[R_CNTSEL].wmask;
    if ((old ^ val) & CNTSEL_BCDCNTEN) {
        s->bcd_frozen = bcd;
        ra8000ce_set_bcd(s, pre_secs, bcd);
    }
    if ((old ^ val) & CNTSEL_BINCNTEN) {
        s->bin_frozen = bin;
        ra8000ce_set_bin(s, pre_secs, bin);
    }
    if ((old ^ val) & CNTSEL_ACCBCD) {
        ra8000ce_latch(s);      /* the other counter's latch */
    }
    if ((old ^ val) & CNTSEL_BCDCNTEN) {
        ra8000ce_resync(s);
    }
}

static void ra8000ce_write_inte(RA8000CEState *s, uint8_t val)
{
    uint8_t old = s->regs[R_TSTP_INTE];
    int64_t pre = ra8000ce_pre(s);

    s->regs[R_TSTP_INTE] = val & ra8000ce_regs[R_TSTP_INTE].wmask;
    if (!(old & INTE_STOP) && (val & INTE_STOP)) {
        s->pre_frozen = pre;
    } else if ((old & INTE_STOP) && !(val & INTE_STOP)) {
        s->pre_off = s->pre_frozen - ra8000ce_clk();
    }
    if (val & INTE_UNIMP & ~old) {
        qemu_log_mask(LOG_UNIMP, "ra8000ce: wakeup timer and event "
                      "interrupts are not modelled (TSTP_INTE 0x%02x)\n", val);
    }
    if (!(val & INTE_UIE)) {
        s->uf_irq = false;      /* 3.5.2 *1: Hi-Z without waiting tRTN1 */
        timer_del(s->uf_release);
    }
    if (!(val & INTE_TIE)) {
        s->tf_irq = false;      /* 3.7.2 *1 */
        timer_del(s->tf_release);
    }
    if ((old ^ val) & INTE_STOP) {
        ra8000ce_resync(s);
    } else {
        ra8000ce_update_int(s);
    }
}

static void ra8000ce_write(RA8000CEState *s, uint8_t a, uint8_t val)
{
    const RA8000CEReg *r;
    uint8_t c;

    if (!ra8000ce_valid(a)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: write of unlisted register "
                      "0x%02x (0x%02x)\n", a, val);
        return;
    }
    if (a >= R_SRAM_FIRST) {
        if (s->regs[R_BUF1_CFG2] & BUF1_CFG2_SRAMMOD) {
            s->regs[a] = val;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: write of time stamp "
                          "buffer 0x%02x out of SRAM mode\n", a);
        }
        return;
    }
    c = ra8000ce_canon(a);
    r = &ra8000ce_regs[c];
    switch (c) {
    case R_SEC ... R_YEAR:
        if (!ra8000ce_accbcd(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: write of 0x%02x in BIN "
                          "mode\n", a);
            return;
        }
        s->tregs[c - R_SEC] = val & r->wmask;
        s->bcd_dirty = true;
        if (c == R_SEC) {
            s->sec_reset = true;    /* SEC (not SEC_MIR) zeroes SUBSEC */
        }
        break;
    case R_SUBSEC_L:
    case R_SUBSEC_H:
        s->subsec[c - R_SUBSEC_L] = val & r->wmask;
        s->subsec_dirty = true;
        break;
    case R_SEC_MIR ... R_YEAR_MIR:
        if (ra8000ce_accbcd(s)) {
            s->tregs[c - R_SEC_MIR] = val & r->wmask;
            s->bcd_dirty = true;
        } else if (c <= R_SEC_BIN4) {
            s->bin[c - R_SEC_MIR] = val & ra8000ce_bin_mask[c - R_SEC_MIR];
            s->bin_dirty = true;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ra8000ce: write of 0x%02x in BIN "
                          "mode\n", a);
        }
        break;
    case R_INTF: {
        uint8_t clear = r->w0c;

        if (a == R_INTF_MIR4) {
            clear &= ~INTF_VLF;     /* VLF is read-only at 0x45 */
        }
        s->regs[c] &= val | ~clear;
        if (!(s->regs[c] & INTF_UF)) {
            s->uf_irq = false;
            timer_del(s->uf_release);
        }
        if (!(s->regs[c] & INTF_TF)) {
            s->tf_irq = false;
            timer_del(s->tf_release);
        }
        ra8000ce_update_int(s);
        break;
    }
    case R_TSTP_INTE:
        ra8000ce_write_inte(s, val);
        break;
    case R_CNTSEL:
        ra8000ce_write_cntsel(s, val);
        break;
    case R_TCTL:
        if (val & TCTL_TE & ~s->regs[c]) {
            s->wt_base = 0;     /* TE 1: from the preset, or from 1 */
            s->wt_origin = ra8000ce_clk();
        } else if (!(val & TCTL_TE)) {
            s->tf_irq = false;
            timer_del(s->tf_release);
        }
        s->regs[c] = val & r->wmask;
        break;
    case R_WTICFG:
        if (val & ~s->regs[c] & (WTICFG_TSEL2 | WTICFG_WTIOUT)) {
            qemu_log_mask(LOG_UNIMP, "ra8000ce: the EVIN2 timer clock and the "
                          "FOUT timer output are not modelled (WTICFG "
                          "0x%02x)\n", val);
        }
        s->regs[c] = val & r->wmask;
        break;
    case R_WTCTL:
        s->regs[c] = val & r->wmask;
        if (val & WTCTL_WTRST) {
            ra8000ce_wt_reset(s);
        }
        break;
    case R_OFS_SUBSEC_L:
        if (val & OFS_OFSEN) {
            qemu_log_mask(LOG_UNIMP, "ra8000ce: the sub-second offset (OFSEN) "
                          "is not modelled\n");
        }
        /* fall through */
    default:
        s->regs[c] = (s->regs[c] & ~r->wmask) | (val & r->wmask);
        if (r->w0c) {
            s->regs[c] &= val | ~r->w0c;
        }
        break;
    }
}

/* -- I2C */

static int ra8000ce_event(I2CSlave *i2c, enum i2c_event event)
{
    RA8000CEState *s = RA8000CE(i2c);

    switch (event) {
    case I2C_START_SEND:
        s->addr_byte = true;
        /* fall through */
    case I2C_START_RECV:
        ra8000ce_catch_up(s);
        ra8000ce_latch(s);
        break;
    case I2C_FINISH:
        ra8000ce_apply(s);
        break;
    default:
        break;
    }
    return 0;
}

static void ra8000ce_next(RA8000CEState *s)
{
    /* only the low 4 bits count; 0xF wraps to 0x0 in the bank (3.1.2) */
    s->ptr = (s->ptr & 0xf0) | ((s->ptr + 1) & 0x0f);
}

static uint8_t ra8000ce_recv(I2CSlave *i2c)
{
    RA8000CEState *s = RA8000CE(i2c);
    uint8_t val = ra8000ce_read(s, s->ptr);

    ra8000ce_next(s);
    return val;
}

static int ra8000ce_send(I2CSlave *i2c, uint8_t data)
{
    RA8000CEState *s = RA8000CE(i2c);

    if (s->addr_byte) {
        s->ptr = data;
        s->addr_byte = false;
        return 0;
    }
    ra8000ce_write(s, s->ptr, data);
    ra8000ce_wt_sync(s);
    ra8000ce_update_int(s);
    ra8000ce_next(s);
    return 0;
}

static void ra8000ce_reset_hold(Object *obj, ResetType type)
{
    RA8000CEState *s = RA8000CE(obj);
    struct tm tm;
    int64_t secs, frac, c1, c2;

    s->addr_byte = false;
    s->bcd_dirty = s->bin_dirty = s->subsec_dirty = s->sec_reset = false;
    if (s->powered) {
        /* battery backed: a board reset keeps the clock and /INT */
        ra8000ce_catch_up(s);
        return;
    }
    s->uf_irq = false;
    timer_del(s->uf_release);
    s->tf_irq = false;
    timer_del(s->tf_release);
    s->wt_counting = false;
    s->wt_base = 0;
    timer_del(s->wt_timer);
    s->powered = true;
    s->ptr = 0;
    for (int i = 0; i < RA_NREGS; i++) {
        s->regs[i] = ra8000ce_regs[i].reset;
    }
    s->wday_offset = 0;
    /* HW-VERIFY(board): on a TDA4VP88 board, after a power-on reset (no charge in the backup cell) the RA8000CE reads INTF 0xc3, the calendar starting at 2000-01-01 00:00:00 (a Saturday) and the binary counter at 0, the undefined ("x") bits of the alarms, SUBSEC and the time stamp buffer 0; with a good BR-1225 cell INTF reads 0x00 and the calendar keeps the time across board power-off, the binary counter holding the seconds since 2000-01-01; TI: not a TI part; Epson ETM64E-03 4.2 gives INTF 1 1 x x x 0 1 1 and the time registers undefined at power-on; check: on a TDA4VP88 board remove the cell, power up and dump RTC registers 0x00-0x1f and 0x60-0x69 over I2C before software sets the clock; with the cell, power-cycle and read INTF and SEC_BIN0-4 (CNTSEL 0x03) */
    if (s->battery_ok) {
        /* QEMU's RTC time, its sub-second from rtc_clock (whole seconds) */
        do {
            c1 = ra8000ce_clk();
            qemu_get_timedate(&tm, 0);
            c2 = ra8000ce_clk();
        } while (c1 / RA_NS != c2 / RA_NS);
        secs = mktimegm(&tm);
        frac = c1 % RA_NS;
        s->regs[R_INTF] = 0;
    } else {
        secs = RA_EPOCH_2000;
        frac = 0;
        c1 = ra8000ce_clk();
    }
    s->pre_off = secs * RA_NS + frac - c1;
    s->pre_frozen = secs * RA_NS + frac;
    s->bcd_delta = 0;
    s->bcd_frozen = secs;
    s->bin_delta = -RA_EPOCH_2000;
    s->bin_frozen = secs - RA_EPOCH_2000;
    ra8000ce_latch(s);
    ra8000ce_resync(s);
}

static const VMStateDescription vmstate_ra8000ce = {
    .name = TYPE_RA8000CE,
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, RA8000CEState),
        VMSTATE_UINT8_ARRAY(regs, RA8000CEState, RA_NREGS),
        VMSTATE_UINT8_ARRAY(tregs, RA8000CEState, RA_TIME_REGS),
        VMSTATE_UINT8_ARRAY(bin, RA8000CEState, RA_BIN_REGS),
        VMSTATE_UINT8_ARRAY(subsec, RA8000CEState, 2),
        VMSTATE_UINT8(ptr, RA8000CEState),
        VMSTATE_BOOL(addr_byte, RA8000CEState),
        VMSTATE_BOOL(bcd_dirty, RA8000CEState),
        VMSTATE_BOOL(bin_dirty, RA8000CEState),
        VMSTATE_BOOL(subsec_dirty, RA8000CEState),
        VMSTATE_BOOL(sec_reset, RA8000CEState),
        VMSTATE_BOOL(powered, RA8000CEState),
        VMSTATE_INT64(pre_off, RA8000CEState),
        VMSTATE_INT64(pre_frozen, RA8000CEState),
        VMSTATE_INT64(bcd_delta, RA8000CEState),
        VMSTATE_INT64(bcd_frozen, RA8000CEState),
        VMSTATE_INT64(bin_delta, RA8000CEState),
        VMSTATE_INT64(bin_frozen, RA8000CEState),
        VMSTATE_UINT8(wday_offset, RA8000CEState),
        VMSTATE_INT64(last_secs, RA8000CEState),
        VMSTATE_BOOL(uf_irq, RA8000CEState),
        VMSTATE_TIMER_PTR(sec_timer, RA8000CEState),
        VMSTATE_TIMER_PTR(uf_release, RA8000CEState),
        VMSTATE_BOOL(tf_irq, RA8000CEState),
        VMSTATE_TIMER_PTR(wt_timer, RA8000CEState),
        VMSTATE_TIMER_PTR(tf_release, RA8000CEState),
        VMSTATE_BOOL(wt_counting, RA8000CEState),
        VMSTATE_UINT8(wt_tsel, RA8000CEState),
        VMSTATE_INT64(wt_origin, RA8000CEState),
        VMSTATE_UINT32(wt_base, RA8000CEState),
        VMSTATE_UINT8_ARRAY(wtcnt, RA8000CEState, 3),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ra8000ce_properties[] = {
    DEFINE_PROP_BOOL("battery-ok", RA8000CEState, battery_ok, true),
};

static void ra8000ce_realize(DeviceState *dev, Error **errp)
{
    RA8000CEState *s = RA8000CE(dev);

    s->sec_timer = timer_new_ns(rtc_clock, ra8000ce_sec_cb, s);
    s->uf_release = timer_new_ns(rtc_clock, ra8000ce_uf_release, s);
    s->wt_timer = timer_new_ns(rtc_clock, ra8000ce_wt_cb, s);
    s->tf_release = timer_new_ns(rtc_clock, ra8000ce_tf_release, s);
    qdev_init_gpio_out_named(dev, &s->int_b, "int-b", 1);
}

static void ra8000ce_unrealize(DeviceState *dev)
{
    RA8000CEState *s = RA8000CE(dev);

    timer_free(s->sec_timer);
    timer_free(s->uf_release);
    timer_free(s->wt_timer);
    timer_free(s->tf_release);
}

static void ra8000ce_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = ra8000ce_event;
    k->recv = ra8000ce_recv;
    k->send = ra8000ce_send;
    rc->phases.hold = ra8000ce_reset_hold;
    dc->realize = ra8000ce_realize;
    dc->unrealize = ra8000ce_unrealize;
    dc->vmsd = &vmstate_ra8000ce;
    dc->desc = "Epson RA8000CE real-time clock (I2C)";
    device_class_set_props(dc, ra8000ce_properties);
}

static const TypeInfo ra8000ce_types[] = {
    {
        .name = TYPE_RA8000CE,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(RA8000CEState),
        .class_init = ra8000ce_class_init,
    },
};

DEFINE_TYPES(ra8000ce_types)
