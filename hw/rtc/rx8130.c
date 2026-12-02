/*
 * Epson RX8130CE real-time clock, I2C interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Epson "RX8130CE Application manual", ETM50E-10 (2026/01/30), 69 pages
 *   (docs/sources.md; downloads/epson-rx8130ce-2026-11-29/RX8130CE_en.pdf).
 *   Section and table numbers below ("13.2.1", "Table 16") are that
 *   manual's. Every register, reset value and behaviour here is from it
 *   unless a comment says "inferred" or "model choice".
 * - Linux drivers/rtc/rtc-ds1307.c (mainline v7.3 and TI 6.6/6.12; chip
 *   type rx_8130, "epson,rx8130"): what a driver does with it (register
 *   offset 0x10, a 7-byte burst for the time, VLF in the flag register,
 *   the alarm through 0x17-0x19 with WADA and AIE, the 4 bytes of RAM at
 *   0x20 as nvmem, CONTROL1 INIEN/CHGEN for the trickle charger).
 * - No code taken from another model; the form follows hw/rtc/rx6110.c.
 *
 * What it does
 * ------------
 * An I2C target at 0x32 (19.4). The first byte of a write is the register
 * address; reads and writes auto-increment, the address going round in
 * its row of 16 (19.6: 10h -> 1Fh -> 10h, 20h -> 2Fh -> 20h, 30h -> 3Fh ->
 * 30h; the same rule for the other rows is inferred). A read without an
 * address goes on from the last one (19.6 3).
 *
 * Registers (13.2.1 Table 12, initial values 13.2.2 Table 13):
 *   10-16  SEC MIN HOUR WEEK DAY MONTH YEAR: BCD, 24 h, WEEK one bit per
 *          day (01h Sunday .. 40h Saturday, its own 7-step counter, 14.1.2),
 *          years 00-99 taken as 2000-2099 (every fourth a leap year,
 *          14.1.3). They are QEMU's RTC time (-rtc base=, clock=) at the
 *          first power-up and count on rtc_clock. The time is held at the
 *          start of each transfer (14.1) and a transfer that wrote time
 *          registers sets the clock at its end; writing SEC clears the
 *          sub-second chain (14.1.1). CONTROL0.STOP 1 freezes it, 1 -> 0
 *          restarts it from the registers (18.5).
 *   17-19  alarm MIN, HOUR, WEEK/DAY with AE in bit 7 (1 = not compared,
 *          14.3.1): compared at each minute carry (Figure 25); a match
 *          sets FLAG.AF; /IRQ is low while AF and CONTROL0.AIE (Table 25),
 *          until AF is written 0. EXTENSION.WADA 0 week (several days may
 *          be set), 1 day of month. All three AE 1: once a minute.
 *   1A-1B  wake-up timer preset; with EXTENSION.TE 1 they read the
 *          running down counter (14.2.1 1). Source clock EXTENSION.TSEL
 *          (Table 16): 4096 Hz, 64 Hz, 1 Hz, 1/60 Hz, 1/3600 Hz. TE 0 -> 1
 *          loads the preset; at zero FLAG.TF is set, the preset reloaded,
 *          and with CONTROL0.TIE /IRQ goes low for tRTN2 (122 us at
 *          4096 Hz, else 7.57 ms; Table 16 minimum values) or until TF or
 *          TIE is written 0 or TE 0 (Tables 17-19). CONTROL0.TSTP pauses
 *          it, TBKE/TBKON choose main/backup counting (Tables 20, 21): the
 *          model is always on the main supply, so TBKE 1 with TBKON 1
 *          never counts. STOP 1 stops the 64 Hz and slower sources.
 *   1C     EXTENSION: FSEL1:0 (FOUT, stored: no FOUT pin modelled), USEL,
 *          TE, WADA, TSEL2:0; initial 04h.
 *   1D     FLAG: VBLF, 0, UF, TF, AF, RSF, VLF, VBFF; initial 06h. VBLF,
 *          UF, TF, AF, RSF, VLF are cleared by writing 0, a 1 is ignored
 *          (Tables 18, 24, 29, 31, 41, 44); bit 6 reads 0; VBFF is read
 *          only (Table 40).
 *   1E     CONTROL0: TEST, STOP, UIE, TIE, AIE, TSTP, TBKON, TBKE.
 *   1F     CONTROL1: SMPTSEL1:0, CHGEN, INIEN, 0, RSVSEL, BFVSEL1:0
 *          (stored; bit 3 reads 0); see "Supply" below.
 *   20-23  user RAM.
 *   30     digital offset DTE, L7-L1: stored; QEMU's clock is not trimmed.
 *   31     EXTENSION1: VBLFE in bit 0; bits 7:1 are "-" test bits and stay
 *          0 (a write of 1 to them is LOG_GUEST_ERROR, model choice).
 * Everything else (00-0F, 24-2F, 32-3F, 40-FF) reads 0 and ignores
 * writes with LOG_GUEST_ERROR: 13.2.1 names them the manufacturer's
 * registers that must not be accessed and gives no contents (searched
 * the whole manual text for each address). The one use the manual gives
 * of them, the software reset of 18.2 (1Eh <- 80h TEST, 50h <- 6Ch,
 * 53h <- 01h, 66h <- 03h, 6Bh <- 02h, 6Bh <- 01h), is modelled as that
 * exact sequence: the registers take their Table 13 values, VLF is set,
 * TEST cleared, time and calendar kept. What a partial or different
 * sequence does is not in the manual: here nothing (inferred).
 *
 * Time update interrupt (14.4): each second (EXTENSION.USEL 0) or minute
 * (USEL 1) carry sets FLAG.UF; with CONTROL0.UIE /IRQ goes low for tRTN1
 * (7.57 ms, the manual's "earliest") or until UF or UIE is written 0.
 * UF is set whether or not UIE is (14.4.1: the function cannot be
 * stopped); the model sets it when the registers are next accessed and
 * runs a timer per second only while UIE needs the /IRQ pulse.
 *
 * /IRQ (3.2: N-channel open drain, alarm, timer and update events): the
 * GPIO output "nirq", the level of the pin (1 released, 0 low).
 *
 * Supply (15, 16): the model is on VDD whenever QEMU runs and has no
 * backup mode. Property battery-ok (default on) is the cell on VBAT. On:
 * at the first power-up the clock is QEMU's RTC time and VLF is 0, as if
 * the cell had kept it while the board was off; RSF is 1 (VDD was below
 * VDET1 meanwhile: inferred from 16). Off: a power-on reset, VLF 1 and
 * RSF 1 (Table 13; Linux: "oscillator failed, set time!", read_time
 * -EINVAL until set_time), the time from 2000-01-01 00:00:00, a Saturday
 * (model choice: Table 13 says undefined). VBLF (Table 41, VBAT below
 * VDET4) is set while the cell is not ok and detection is on (INIEN set
 * once, and EXTENSION1.VBLFE or CHGEN, Table 42); VBFF (Table 40) reads
 * 1 while the cell is ok and being charged with a full-charge level set
 * (INIEN, CHGEN, BFVSEL != 11b): both evaluated at each transfer, not
 * once a second (model choice). A machine reset keeps time, registers
 * and RAM: the chip is not reset by the SoC and is battery backed.
 *
 * Not modelled: the FOUT and /RST pins, the bus time-out of 0.95 s
 * (19.3), the first-period error of the wake-up timer (Figure 20: the
 * first period here is a full one), the digital offset's effect, the
 * 1.46 ms alarm delay (14.3), year 2100.
 */

/*
 * HW-VERIFY(rx8130): register addresses outside the manual's table (ETM50E-10 Table 12: 10h-1Fh, 20h-23h, 30h-32h) read 0 and ignore writes; Epson: silent; check: i2c md 0x32 0x00 0x40 on an Aquila AM69 SoM (U-Boot, bus of wkup_i2c0)
 * HW-VERIFY(rx8130): TSEL 5-7 give the wake-up timer no source clock (it stands); Epson: the TSEL table lists 0-4 only; check: write TSEL 5 with TE 1 and a count of 1, read the counter and TF after 2 s
 * HW-VERIFY(rx8130): an incomplete software-reset sequence does nothing; Epson: gives only the full sequence; check: write the sequence less its last step, read the time registers back unchanged
 * HW-VERIFY(rx8130): at power-up with a good backup cell RSF reads 1 and the time is kept; with none VLF is 1 and the time starts at 2000-01-01; Epson: VLF and reset values stated, RSF's power-up value and the calendar's start not outright; check: read 1Dh-1Eh and 10h-16h after a cold power-up with and without the cell
 * HW-VERIFY(rx8130): VBLF and VBFF are evaluated at each I2C transfer and tRTN is the manual's minimum; Epson: gives the detection period as a range; check: lower VBAT below VDET with a bench supply and time when VBLF sets
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bcd.h"
#include "qemu/cutils.h"
#include "qemu/timer.h"
#include "hw/i2c/i2c.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/rtc/rx8130.h"
#include "migration/vmstate.h"
#include "system/rtc.h"
#include "system/system.h"
#include "qom/object.h"

#define RX8130_NREGS        0x40    /* storage for addresses 00h-3Fh */

/* 13.2.1 Table 12 */
#define R_SEC               0x10
#define R_MIN               0x11
#define R_HOUR              0x12
#define R_WEEK              0x13
#define R_DAY               0x14
#define R_MONTH             0x15
#define R_YEAR              0x16
#define R_ALMIN             0x17
#define R_ALHOUR            0x18
#define R_ALWD              0x19
#define R_TC0               0x1a
#define R_TC1               0x1b
#define R_EXT               0x1c
#define R_FLAG              0x1d
#define R_CTRL0             0x1e
#define R_CTRL1             0x1f
#define R_RAM0              0x20
#define R_RAM3              0x23
#define R_DOFF              0x30
#define R_EXT1              0x31

#define AL_AE               BIT(7)

#define EXT_TSEL            0x07
#define EXT_WADA            BIT(3)
#define EXT_TE              BIT(4)
#define EXT_USEL            BIT(5)

#define FLAG_VBFF           BIT(0)
#define FLAG_VLF            BIT(1)
#define FLAG_RSF            BIT(2)
#define FLAG_AF             BIT(3)
#define FLAG_TF             BIT(4)
#define FLAG_UF             BIT(5)
#define FLAG_VBLF           BIT(7)
#define FLAG_W0C            (FLAG_VBLF | FLAG_UF | FLAG_TF | FLAG_AF | \
                             FLAG_RSF | FLAG_VLF)

#define CTRL0_TBKE          BIT(0)
#define CTRL0_TBKON         BIT(1)
#define CTRL0_TSTP          BIT(2)
#define CTRL0_AIE           BIT(3)
#define CTRL0_TIE           BIT(4)
#define CTRL0_UIE           BIT(5)
#define CTRL0_STOP          BIT(6)
#define CTRL0_TEST          BIT(7)

#define CTRL1_BFVSEL        0x03
#define CTRL1_CHGEN         BIT(5)
#define CTRL1_INIEN         BIT(4)
#define CTRL1_MASK          0xf7    /* bit 3: "0", writing invalid */

#define EXT1_VBLFE          BIT(0)

/* 13.2.2 Table 13 */
#define EXT_INIT            0x04
#define FLAG_INIT           (FLAG_RSF | FLAG_VLF)

/* Table 16 "Auto release time tRTN2 (Min.)" and 14.4 tRTN1 "earliest" */
#define TRTN2_4096_NS       122000
#define TRTN2_NS            7570000
#define TRTN1_NS            7570000

/* The alarm is evaluated for at most this many past minute carries */
#define ALARM_CATCH_UP_MIN  (366 * 24 * 60)

OBJECT_DECLARE_SIMPLE_TYPE(RX8130State, RX8130)

struct RX8130State {
    I2CSlave parent_obj;

    uint8_t regs[RX8130_NREGS];
    uint8_t ptr;
    bool addr_byte;         /* the next byte written is the address */
    bool time_dirty;        /* time registers written in this transfer */
    bool sec_written;       /* SEC among them: clears the sub-seconds */
    bool powered;           /* first power-up done (battery keeps it) */
    bool inien_seen;        /* INIEN was 1 once since power-on (Table 35) */
    uint8_t swrst_step;     /* progress in the 18.2 software reset */

    /* The clock: chip time ref_time (s since 1970) at rtc_clock ref_ns */
    int64_t ref_time;
    int64_t ref_ns;
    int64_t last_eval;      /* chip time whose carries have been seen */
    uint8_t wday_offset;

    /* The wake-up timer's down counter */
    uint16_t tc;            /* while not counting */
    bool tc_running;
    int64_t tc_expire_ns;   /* rtc_clock time of zero, while counting */

    bool tf_irq;            /* /IRQ low for a timer event (tRTN2) */
    bool uf_irq;            /* /IRQ low for an update event (tRTN1) */
    QEMUTimer *tick;        /* next second or minute carry */
    QEMUTimer *tc_timer;    /* the down counter's zero */
    QEMUTimer *tf_release;
    QEMUTimer *uf_release;
    qemu_irq nirq;

    bool battery_ok;        /* property */
};

/* 13.2.1 Table 12: the bits that exist in 10h-16h */
static const uint8_t rx8130_time_mask[R_YEAR - R_SEC + 1] = {
    0x7f, 0x7f, 0x3f, 0x7f, 0x3f, 0x1f, 0xff,
};

static int64_t rx8130_now(void)
{
    return qemu_clock_get_ns(rtc_clock);
}

static bool rx8130_stopped(RX8130State *s)
{
    return s->regs[R_CTRL0] & CTRL0_STOP;
}

/* 14.2.4 Figure 23, 14.3.3 Figure 25, 14.4.2 Figure 27 */
static void rx8130_update_irq(RX8130State *s)
{
    uint8_t c0 = s->regs[R_CTRL0];
    bool low = ((s->regs[R_FLAG] & FLAG_AF) && (c0 & CTRL0_AIE)) ||
               (s->tf_irq && (c0 & CTRL0_TIE)) ||
               (s->uf_irq && (c0 & CTRL0_UIE));

    qemu_set_irq(s->nirq, !low);
}

/* Chip time in seconds; frozen in ref_time while STOP is 1 */
static int64_t rx8130_time(RX8130State *s, int64_t now)
{
    int64_t d = now - s->ref_ns;

    if (rx8130_stopped(s)) {
        return s->ref_time;
    }
    /* floor: the host clock may have been set back */
    return s->ref_time + (d >= 0 ? d / NANOSECONDS_PER_SECOND :
                          -((-d + NANOSECONDS_PER_SECOND - 1) /
                            NANOSECONDS_PER_SECOND));
}

static void rx8130_gmtime(RX8130State *s, int64_t t, struct tm *tm)
{
    time_t tt = t;

    gmtime_r(&tt, tm);
    tm->tm_wday = (tm->tm_wday + s->wday_offset) % 7;
}

/* Copies the counting clock into SEC..YEAR (14.1). */
static void rx8130_latch_time(RX8130State *s, int64_t now)
{
    struct tm tm;

    rx8130_gmtime(s, rx8130_time(s, now), &tm);
    s->regs[R_SEC] = to_bcd(tm.tm_sec);
    s->regs[R_MIN] = to_bcd(tm.tm_min);
    s->regs[R_HOUR] = to_bcd(tm.tm_hour);
    s->regs[R_WEEK] = 1 << tm.tm_wday;          /* 14.1.2 Table 15 */
    s->regs[R_DAY] = to_bcd(tm.tm_mday);
    s->regs[R_MONTH] = to_bcd(tm.tm_mon + 1);
    s->regs[R_YEAR] = to_bcd(tm.tm_year % 100);
}

static void rx8130_arm_tick(RX8130State *s, int64_t now)
{
    int64_t t, next;

    if (rx8130_stopped(s)) {
        timer_del(s->tick);
        return;
    }
    t = rx8130_time(s, now);
    /* each second only while the update interrupt needs its /IRQ pulse */
    if ((s->regs[R_CTRL0] & CTRL0_UIE) && !(s->regs[R_EXT] & EXT_USEL)) {
        next = t + 1;
    } else {
        next = (t / 60 + 1) * 60;
    }
    timer_mod_ns(s->tick, s->ref_ns +
                 (next - s->ref_time) * NANOSECONDS_PER_SECOND);
}

/* 14.3.1 and Figure 25: the comparison made at a minute carry */
static bool rx8130_alarm_match(RX8130State *s, int64_t t)
{
    uint8_t almin = s->regs[R_ALMIN], alhour = s->regs[R_ALHOUR];
    uint8_t alwd = s->regs[R_ALWD];
    struct tm tm;

    rx8130_gmtime(s, t, &tm);
    if (!(almin & AL_AE) && (almin & 0x7f) != to_bcd(tm.tm_min)) {
        return false;
    }
    if (!(alhour & AL_AE) && (alhour & 0x3f) != to_bcd(tm.tm_hour)) {
        return false;
    }
    if (!(alwd & AL_AE)) {
        if (s->regs[R_EXT] & EXT_WADA) {            /* Table 23: day */
            if ((alwd & 0x3f) != to_bcd(tm.tm_mday)) {
                return false;
            }
        } else if (!(alwd & 0x7f & (1 << tm.tm_wday))) {
            return false;
        }
    }
    return true;
}

/*
 * Sees the second and minute carries since last_eval: the update flag
 * (14.4) and the alarm (14.3). Nothing counts while STOP is 1 (13.3.5 7).
 */
static void rx8130_catch_up(RX8130State *s, int64_t now)
{
    int64_t t, m0, m1, carry;
    bool minute;

    if (rx8130_stopped(s)) {
        return;
    }
    t = rx8130_time(s, now);
    if (t <= s->last_eval) {
        s->last_eval = t;
        return;
    }
    m0 = s->last_eval / 60;
    m1 = t / 60;
    minute = m1 > m0;
    if (minute && !(s->regs[R_FLAG] & FLAG_AF)) {
        if (m1 - m0 > ALARM_CATCH_UP_MIN) {
            m0 = m1 - ALARM_CATCH_UP_MIN;
        }
        for (int64_t m = m0 + 1; m <= m1; m++) {
            if (rx8130_alarm_match(s, m * 60)) {
                s->regs[R_FLAG] |= FLAG_AF;
                break;
            }
        }
    }
    if (s->regs[R_EXT] & EXT_USEL) {                /* Table 28 */
        carry = minute ? m1 * 60 : -1;
    } else {
        carry = t;
    }
    if (carry >= 0) {
        int64_t release = s->ref_ns + (carry - s->ref_time) *
                          NANOSECONDS_PER_SECOND + TRTN1_NS;

        s->regs[R_FLAG] |= FLAG_UF;
        if ((s->regs[R_CTRL0] & CTRL0_UIE) && now < release) {
            s->uf_irq = true;
            timer_mod_ns(s->uf_release, release);
        }
    }
    s->last_eval = t;
    rx8130_update_irq(s);
}

/*
 * Sets the clock from SEC..YEAR. @clear_subsec: SEC was written, or the
 * clock restarts from STOP: the count below one second starts at 0
 * (14.1.1 1, 18.5); otherwise the running second keeps its phase.
 */
static void rx8130_set_time(RX8130State *s, int64_t now, bool clear_subsec)
{
    struct tm tm = { 0 }, chk;
    uint8_t week = s->regs[R_WEEK] & 0x7f;
    time_t tt;
    int64_t frac;

    tm.tm_sec = from_bcd(s->regs[R_SEC]);
    tm.tm_min = from_bcd(s->regs[R_MIN]);
    tm.tm_hour = from_bcd(s->regs[R_HOUR]);
    tm.tm_mday = from_bcd(s->regs[R_DAY]);
    tm.tm_mon = from_bcd(s->regs[R_MONTH]) - 1;
    tm.tm_year = from_bcd(s->regs[R_YEAR]) + 100;
    if (!week || (week & (week - 1))) {
        /* 14.1.2: "Do not set 1 to more than one day at the same time" */
        qemu_log_mask(LOG_GUEST_ERROR, "rx8130: WEEK 0x%02x is not one "
                      "bit\n", s->regs[R_WEEK]);
    }
    if (tm.tm_sec > 59 || tm.tm_min > 59 || tm.tm_hour > 23 ||
        tm.tm_mday < 1 || tm.tm_mday > 31 || tm.tm_mon < 0 ||
        tm.tm_mon > 11) {
        /* 14.1: non-existent time data "may interfere with normal
         * operation"; the model counts on from what mktimegm() makes */
        qemu_log_mask(LOG_GUEST_ERROR, "rx8130: non-existent time written\n");
        tm.tm_mon = MAX(0, MIN(tm.tm_mon, 11));
    }
    tt = mktimegm(&tm);

    if (!rx8130_stopped(s)) {
        if (clear_subsec) {
            s->ref_ns = now;
        } else {
            frac = (now - s->ref_ns) % NANOSECONDS_PER_SECOND;
            if (frac < 0) {
                frac += NANOSECONDS_PER_SECOND;
            }
            s->ref_ns = now - frac;
        }
    }
    s->ref_time = tt;
    s->last_eval = tt;
    gmtime_r(&tt, &chk);
    s->wday_offset = ((week ? ctz32(week) : 0) - chk.tm_wday + 7) % 7;
    s->time_dirty = false;
    s->sec_written = false;
    rx8130_arm_tick(s, now);
}

/* ---- wake-up timer (14.2) ---- */

/* Table 16: the source clock's period as num/den seconds; false: none */
static bool rx8130_tc_period(uint8_t ext, int64_t *num, int64_t *den)
{
    switch (ext & EXT_TSEL) {
    case 0:
        *num = 1;
        *den = 4096;
        return true;
    case 1:
        *num = 1;
        *den = 64;
        return true;
    case 2:
        *num = 1;
        *den = 1;
        return true;
    case 3:
        *num = 60;
        *den = 1;
        return true;
    case 4:
        *num = 3600;
        *den = 1;
        return true;
    default:
        /*
         * TSEL 5-7 are not in Table 16 nor anywhere else in the manual
         * (searched for "TSEL" and the bit patterns): no source clock,
         * the counter stands (inferred).
         */
        return false;
    }
}

/* Tables 17, 20, 21: does the down counter count? */
static bool rx8130_tc_counts(RX8130State *s)
{
    uint8_t ext = s->regs[R_EXT], c0 = s->regs[R_CTRL0];
    int64_t num, den;

    if (!(ext & EXT_TE) || !rx8130_tc_period(ext, &num, &den)) {
        return false;
    }
    if (c0 & CTRL0_TBKE) {
        /* Table 20: TBKON 0 counts on VDD, 1 in backup mode only (never
         * here); Table 21: TSTP is invalid with TBKE 1 */
        if (c0 & CTRL0_TBKON) {
            return false;
        }
    } else if (c0 & CTRL0_TSTP) {
        return false;
    }
    /* Table 21: STOP 1 stops the 64 Hz, 1 Hz, 1/60 Hz, 1/3600 Hz sources */
    if ((c0 & CTRL0_STOP) && (ext & EXT_TSEL) != 0) {
        return false;
    }
    return true;
}

static uint16_t rx8130_tc_preset(RX8130State *s)
{
    return s->regs[R_TC0] | (s->regs[R_TC1] << 8);
}

static int64_t rx8130_tc_ns(uint8_t ext, uint16_t count)
{
    int64_t num = 1, den = 1;

    rx8130_tc_period(ext, &num, &den);
    return (int64_t)count * NANOSECONDS_PER_SECOND * num / den;
}

/* The counter's value now */
static uint16_t rx8130_tc_value(RX8130State *s, int64_t now)
{
    int64_t num = 1, den = 1, left, n;

    if (!s->tc_running) {
        return s->tc;
    }
    rx8130_tc_period(s->regs[R_EXT], &num, &den);
    left = s->tc_expire_ns - now;
    if (left <= 0) {
        return 1;
    }
    n = (left * den + NANOSECONDS_PER_SECOND * num - 1) /
        (NANOSECONDS_PER_SECOND * num);
    return MIN(MAX(n, 1), 0xffff);
}

static void rx8130_tc_pause(RX8130State *s, int64_t now)
{
    if (s->tc_running) {
        s->tc = rx8130_tc_value(s, now);
        s->tc_running = false;
        timer_del(s->tc_timer);
    }
}

static void rx8130_tc_resume(RX8130State *s, int64_t now)
{
    /* Table 22: a preset of 0 gives no interrupt: the counter stands */
    if (!s->tc_running && s->tc && rx8130_tc_counts(s)) {
        s->tc_running = true;
        s->tc_expire_ns = now + rx8130_tc_ns(s->regs[R_EXT], s->tc);
        timer_mod_ns(s->tc_timer, s->tc_expire_ns);
    }
}

static void rx8130_tc_zero(void *opaque)
{
    RX8130State *s = opaque;
    int64_t now = rx8130_now();
    bool fast = (s->regs[R_EXT] & EXT_TSEL) == 0;
    int64_t at = s->tc_expire_ns;

    s->tc_running = false;
    s->regs[R_FLAG] |= FLAG_TF;                     /* Table 18 */
    if (s->regs[R_CTRL0] & CTRL0_TIE) {             /* Table 19 */
        s->tf_irq = true;
        timer_mod_ns(s->tf_release,
                     now + (fast ? TRTN2_4096_NS : TRTN2_NS));
    }
    /* Figure 20: the preset is loaded again and the count goes on */
    s->tc = rx8130_tc_preset(s);
    rx8130_tc_resume(s, at > now - NANOSECONDS_PER_SECOND ? at : now);
    rx8130_update_irq(s);
}

static void rx8130_tf_release(void *opaque)
{
    RX8130State *s = opaque;

    s->tf_irq = false;
    rx8130_update_irq(s);
}

static void rx8130_uf_release(void *opaque)
{
    RX8130State *s = opaque;

    s->uf_irq = false;
    rx8130_update_irq(s);
}

static void rx8130_tick(void *opaque)
{
    RX8130State *s = opaque;
    int64_t now = rx8130_now();

    rx8130_catch_up(s, now);
    rx8130_arm_tick(s, now);
}

/* ---- supply flags (15.5, 15.6) ---- */

static void rx8130_supply_flags(RX8130State *s)
{
    uint8_t c1 = s->regs[R_CTRL1];
    bool detect = s->inien_seen &&
                  ((s->regs[R_EXT1] & EXT1_VBLFE) || (c1 & CTRL1_CHGEN));

    if (detect && !s->battery_ok) {
        s->regs[R_FLAG] |= FLAG_VBLF;               /* Tables 41, 42 */
    }
}

static bool rx8130_vbff(RX8130State *s)
{
    uint8_t c1 = s->regs[R_CTRL1];

    /* Table 40; Table 39: BFVSEL 11b is "OFF (charging without limit)" */
    return s->battery_ok && (c1 & CTRL1_INIEN) && (c1 & CTRL1_CHGEN) &&
           (c1 & CTRL1_BFVSEL) != CTRL1_BFVSEL;
}

/* 13.2.2 Table 13: the registers with a defined initial value */
static void rx8130_init_regs(RX8130State *s)
{
    s->regs[R_EXT] = EXT_INIT;
    s->regs[R_FLAG] = FLAG_INIT;
    s->regs[R_CTRL0] = 0;
    s->regs[R_CTRL1] = 0;
    s->regs[R_DOFF] = 0;
    s->regs[R_EXT1] = 0;
    s->inien_seen = false;
    s->swrst_step = 0;
    s->tc_running = false;
    s->tc = 0;
    s->tf_irq = false;
    s->uf_irq = false;
    timer_del(s->tc_timer);
    timer_del(s->tf_release);
    timer_del(s->uf_release);
}

/* 18.2 step 10: as a power-on reset but time and calendar are kept */
static void rx8130_software_reset(RX8130State *s, int64_t now)
{
    bool was_stopped = rx8130_stopped(s);

    rx8130_init_regs(s);
    if (was_stopped) {
        rx8130_set_time(s, now, true);
    }
    rx8130_arm_tick(s, now);
    rx8130_update_irq(s);
}

/* 18.2 steps 6-10, after TEST was set in step 5 */
static void rx8130_test_write(RX8130State *s, uint8_t reg, uint8_t val)
{
    static const uint8_t seq[][2] = {
        { 0x50, 0x6c }, { 0x53, 0x01 }, { 0x66, 0x03 }, { 0x6b, 0x02 },
        { 0x6b, 0x01 },
    };

    if (s->swrst_step >= 1 && s->swrst_step <= ARRAY_SIZE(seq) &&
        reg == seq[s->swrst_step - 1][0] &&
        val == seq[s->swrst_step - 1][1]) {
        if (s->swrst_step == ARRAY_SIZE(seq)) {
            rx8130_software_reset(s, rx8130_now());
        } else {
            s->swrst_step++;
        }
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "rx8130: write 0x%02x to register 0x%02x, "
                  "one of the manufacturer's (13.2.1)\n", val, reg);
    s->swrst_step = (s->regs[R_CTRL0] & CTRL0_TEST) ? 1 : 0;
}

static void rx8130_write(RX8130State *s, uint8_t reg, uint8_t val)
{
    int64_t now = rx8130_now();
    uint8_t old;
    bool counted;

    switch (reg) {
    case R_SEC ... R_YEAR:
        s->regs[reg] = val & rx8130_time_mask[reg - R_SEC];
        s->time_dirty = true;
        if (reg == R_SEC) {
            s->sec_written = true;
        }
        break;
    case R_ALMIN ... R_ALWD:        /* all 8 bits: AE and RAM bits */
    case R_RAM0 ... R_RAM3:
    case R_DOFF:
        s->regs[reg] = val;
        break;
    case R_TC0:
    case R_TC1:
        /*
         * The preset (14.2.1 1: to be written with TE 0). Written with
         * TE 1 it is what the counter reloads at its next zero (inferred).
         */
        s->regs[reg] = val;
        break;
    case R_EXT:
        old = s->regs[reg];
        counted = rx8130_tc_counts(s);
        if (counted && ((old ^ val) & (EXT_TSEL | EXT_TE))) {
            rx8130_tc_pause(s, now);
        }
        s->regs[reg] = val;
        if (!(val & EXT_TE)) {
            /* Table 17: stopped, /IRQ released, the preset loaded */
            rx8130_tc_pause(s, now);
            s->tc = rx8130_tc_preset(s);
            s->tf_irq = false;
            timer_del(s->tf_release);
        } else if (!(old & EXT_TE)) {
            s->tc = rx8130_tc_preset(s);            /* 14.2.2 */
        }
        rx8130_tc_resume(s, now);
        rx8130_arm_tick(s, now);                    /* USEL */
        rx8130_update_irq(s);
        break;
    case R_FLAG:
        old = s->regs[reg];
        /* write 0 to clear, 1 is ignored; bit 6 is 0; VBFF read only */
        s->regs[reg] = old & (val | ~FLAG_W0C) & FLAG_W0C;
        if (!(val & FLAG_TF)) {                     /* Table 18 */
            s->tf_irq = false;
            timer_del(s->tf_release);
        }
        if (!(val & FLAG_UF)) {                     /* Table 29 */
            s->uf_irq = false;
            timer_del(s->uf_release);
        }
        rx8130_update_irq(s);
        break;
    case R_CTRL0:
        old = s->regs[reg];
        if (!(old & CTRL0_STOP) && (val & CTRL0_STOP)) {
            /* freeze: the registers hold the time from here */
            if (s->time_dirty) {
                rx8130_set_time(s, now, s->sec_written);
            }
            s->ref_time = rx8130_time(s, now);
            s->regs[reg] = val;
            rx8130_latch_time(s, now);
        } else if ((old & CTRL0_STOP) && !(val & CTRL0_STOP)) {
            /* 18.5: "Clock is started at the time" */
            s->regs[reg] = val;
            rx8130_set_time(s, now, true);
        } else {
            s->regs[reg] = val;
        }
        if (!(val & CTRL0_TIE)) {                   /* Table 19 */
            s->tf_irq = false;
            timer_del(s->tf_release);
        }
        if (!(val & CTRL0_UIE)) {                   /* Table 30 */
            s->uf_irq = false;
            timer_del(s->uf_release);
        }
        if (val & CTRL0_TEST) {
            /* 13.2.1: the manufacturer's test bit, "be sure to set 0";
             * its one documented use is the software reset of 18.2 */
            if (!(old & CTRL0_TEST)) {
                s->swrst_step = 1;
            }
        } else {
            s->swrst_step = 0;
        }
        /* Table 21: TSTP, TBKE/TBKON and STOP hold the counter's value */
        if (s->tc_running && !rx8130_tc_counts(s)) {
            rx8130_tc_pause(s, now);
        }
        rx8130_tc_resume(s, now);
        rx8130_arm_tick(s, now);
        rx8130_update_irq(s);
        break;
    case R_CTRL1:
        s->regs[reg] = val & CTRL1_MASK;
        if (val & CTRL1_INIEN) {
            s->inien_seen = true;                   /* Table 35 */
        }
        break;
    case R_EXT1:
        if (val & ~EXT1_VBLFE) {
            qemu_log_mask(LOG_GUEST_ERROR, "rx8130: test bits of register "
                          "0x31 written 1 (0x%02x)\n", val);
        }
        s->regs[reg] = val & EXT1_VBLFE;
        break;
    default:
        rx8130_test_write(s, reg, val);
        break;
    }
}

static uint8_t rx8130_read(RX8130State *s, uint8_t reg)
{
    uint16_t tc;

    switch (reg) {
    case R_TC0:
    case R_TC1:
        /* 14.2.1 1: the preset with TE 0, the counting value with TE 1 */
        if (!(s->regs[R_EXT] & EXT_TE)) {
            return s->regs[reg];
        }
        tc = rx8130_tc_value(s, rx8130_now());
        return reg == R_TC0 ? tc & 0xff : tc >> 8;
    case R_FLAG:
        return s->regs[reg] | (rx8130_vbff(s) ? FLAG_VBFF : 0);
    case R_SEC ... R_YEAR:
    case R_ALMIN ... R_ALWD:
    case R_EXT:
    case R_CTRL0:
    case R_CTRL1:
    case R_RAM0 ... R_RAM3:
    case R_DOFF:
    case R_EXT1:
        return s->regs[reg];
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "rx8130: read of register 0x%02x, "
                      "one of the manufacturer's (13.2.1)\n", reg);
        return 0;
    }
}

/* 19.6: the address goes round in its row of 16 */
static void rx8130_next(RX8130State *s)
{
    s->ptr = (s->ptr & 0xf0) | ((s->ptr + 1) & 0x0f);
}

static int rx8130_event(I2CSlave *i2c, enum i2c_event event)
{
    RX8130State *s = RX8130(i2c);
    int64_t now = rx8130_now();

    switch (event) {
    case I2C_START_SEND:
        s->addr_byte = true;
        /* fall through */
    case I2C_START_RECV:
        rx8130_catch_up(s, now);
        rx8130_supply_flags(s);
        if (!rx8130_stopped(s) && !s->time_dirty) {
            rx8130_latch_time(s, now);
        }
        break;
    case I2C_FINISH:
        if (s->time_dirty && !rx8130_stopped(s)) {
            rx8130_set_time(s, now, s->sec_written);
        }
        break;
    default:
        break;
    }
    return 0;
}

static uint8_t rx8130_recv(I2CSlave *i2c)
{
    RX8130State *s = RX8130(i2c);
    uint8_t val = rx8130_read(s, s->ptr);

    rx8130_next(s);
    return val;
}

static int rx8130_send(I2CSlave *i2c, uint8_t data)
{
    RX8130State *s = RX8130(i2c);

    if (s->addr_byte) {
        s->ptr = data;
        s->addr_byte = false;
        return 0;
    }
    rx8130_write(s, s->ptr, data);
    rx8130_next(s);
    return 0;
}

static void rx8130_reset_hold(Object *obj, ResetType type)
{
    RX8130State *s = RX8130(obj);
    int64_t now = rx8130_now();
    struct tm tm;

    s->addr_byte = false;
    if (s->powered) {
        /* not reset by the SoC, battery backed: all of it is kept */
        rx8130_update_irq(s);
        return;
    }
    s->powered = true;
    s->ptr = 0;
    memset(s->regs, 0, sizeof(s->regs));
    rx8130_init_regs(s);
    s->time_dirty = false;
    s->sec_written = false;
    s->wday_offset = 0;
    if (s->battery_ok) {
        /* kept by the cell: QEMU's RTC time, on its second boundaries */
        qemu_get_timedate(&tm, 0);
        s->ref_time = mktimegm(&tm);
        s->ref_ns = now - now % NANOSECONDS_PER_SECOND;
        s->regs[R_FLAG] &= ~FLAG_VLF;
    } else {
        /* 2000-01-01 00:00:00, a Saturday (model choice) */
        s->ref_time = 946684800;
        s->ref_ns = now;
    }
    s->last_eval = s->ref_time;
    rx8130_latch_time(s, now);
    rx8130_arm_tick(s, now);
    rx8130_update_irq(s);
}

static void rx8130_realize(DeviceState *dev, Error **errp)
{
    RX8130State *s = RX8130(dev);

    s->tick = timer_new_ns(rtc_clock, rx8130_tick, s);
    s->tc_timer = timer_new_ns(rtc_clock, rx8130_tc_zero, s);
    s->tf_release = timer_new_ns(rtc_clock, rx8130_tf_release, s);
    s->uf_release = timer_new_ns(rtc_clock, rx8130_uf_release, s);
    qdev_init_gpio_out_named(dev, &s->nirq, "nirq", 1);
}

static void rx8130_unrealize(DeviceState *dev)
{
    RX8130State *s = RX8130(dev);

    timer_free(s->tick);
    timer_free(s->tc_timer);
    timer_free(s->tf_release);
    timer_free(s->uf_release);
}

static const VMStateDescription vmstate_rx8130 = {
    .name = TYPE_RX8130,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, RX8130State),
        VMSTATE_UINT8_ARRAY(regs, RX8130State, RX8130_NREGS),
        VMSTATE_UINT8(ptr, RX8130State),
        VMSTATE_BOOL(addr_byte, RX8130State),
        VMSTATE_BOOL(time_dirty, RX8130State),
        VMSTATE_BOOL(sec_written, RX8130State),
        VMSTATE_BOOL(powered, RX8130State),
        VMSTATE_BOOL(inien_seen, RX8130State),
        VMSTATE_UINT8(swrst_step, RX8130State),
        VMSTATE_INT64(ref_time, RX8130State),
        VMSTATE_INT64(ref_ns, RX8130State),
        VMSTATE_INT64(last_eval, RX8130State),
        VMSTATE_UINT8(wday_offset, RX8130State),
        VMSTATE_UINT16(tc, RX8130State),
        VMSTATE_BOOL(tc_running, RX8130State),
        VMSTATE_INT64(tc_expire_ns, RX8130State),
        VMSTATE_BOOL(tf_irq, RX8130State),
        VMSTATE_BOOL(uf_irq, RX8130State),
        VMSTATE_TIMER_PTR(tick, RX8130State),
        VMSTATE_TIMER_PTR(tc_timer, RX8130State),
        VMSTATE_TIMER_PTR(tf_release, RX8130State),
        VMSTATE_TIMER_PTR(uf_release, RX8130State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rx8130_properties[] = {
    DEFINE_PROP_BOOL("battery-ok", RX8130State, battery_ok, true),
};

static void rx8130_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = rx8130_event;
    k->recv = rx8130_recv;
    k->send = rx8130_send;
    rc->phases.hold = rx8130_reset_hold;
    dc->realize = rx8130_realize;
    dc->unrealize = rx8130_unrealize;
    dc->vmsd = &vmstate_rx8130;
    dc->desc = "Epson RX8130CE real-time clock (I2C)";
    device_class_set_props(dc, rx8130_properties);
}

static const TypeInfo rx8130_types[] = {
    {
        .name = TYPE_RX8130,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(RX8130State),
        .class_init = rx8130_class_init,
    },
};

DEFINE_TYPES(rx8130_types)
