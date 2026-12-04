/*
 * Epson RX6110 (RX6110SA) real-time clock, I2C interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * An I2C device (-device rx6110,bus=,address=0x32), from the
 * register map of Linux's drivers/rtc/rtc-rx6110.c (TI 6.12.57) and what
 * is known of the Epson RX6110SA application manual (not read: see
 * docs/j784s4/boards/rico.md). No code taken from another model; the time
 * keeping follows hw/misc/tps6594.c (rtc_clock + an offset).
 *
 * Bus: I2C only. The chip also has a SPI mode (chosen by a pin), not
 * modelled. An I2C write's first byte is the register pointer; reads and
 * writes auto-increment. Bit 7 of the pointer is ignored: Linux's regmap
 * sets it on every read (read_flag_mask 0x80, for SPI and I2C alike).
 *
 * Registers 0x10-0x16 (SEC, MIN, HOUR, WEEK one-hot, DAY, MONTH, YEAR;
 * BCD, 24 h, years 00-99 = 2000-2099) are QEMU's RTC time plus an offset
 * while CTRL.STOP is 0, so -rtc base= and clock= apply. The time is
 * latched at the start of each transfer, so a burst read is consistent;
 * time registers written in a transfer set the clock at its end (or when
 * STOP goes 1 -> 0). With STOP 1 the time is frozen in the registers.
 * FLAG (0x1E) bits VLF, AF, TF, UF are cleared by writing 0, never set by
 * writing 1. The user RAM 0x20-0x2F, RES1-RES3, IRQ (0x32) and EXT.FSEL
 * (no FOUT pin) are stored only.
 *
 * Interrupts, as the Epson RX-series parts with this register block
 * (RX8130 in hw/rtc/rx8130.c, bit names from Linux's rtc-rx6110.c):
 *   alarm   ALMIN/ALHOUR/ALWDAY (0x18-0x1A), bit 7 AE = not compared,
 *           EXT.WADA 0 week (one-hot, several days allowed), 1 day of
 *           month; compared at each minute carry, a match sets FLAG.AF;
 *           /IRQ is low while AF and CTRL.AIE.
 *   timer   12-bit preset TCOUNT0 + TCOUNT1[3:0], source EXT.TSEL 0-4
 *           (4096 Hz, 64 Hz, 1 Hz, 1/60 Hz, 1/3600 Hz); EXT.TE 0 -> 1
 *           starts it; at zero FLAG.TF is set and the preset reloaded;
 *           with CTRL.TIE /IRQ pulses low (122 us at 4096 Hz, else
 *           7.57 ms) or until TF/TIE is written 0. CTRL.TSTP (TBKE 0) or
 *           TBKE+TBKON (backup only: never here) pause it, as does STOP for
 *           the 64 Hz and slower sources; a resume starts a whole period.
 *   update  each second (EXT.USEL 0) or minute (1) carry sets FLAG.UF,
 *           whether or not CTRL.UIE; with UIE /IRQ pulses low 7.57 ms.
 * The flags are brought up to date at each transfer's start and, while
 * AIE or UIE is set, by a once-a-second tick. GPIO output "nirq" is the
 * /IRQ pin level (1 released, 0 low; open drain, not wired on the board).
 */
/* HW-VERIFY(board): the RX6110's alarm, fixed-cycle timer and time-update interrupts behave as the RX8130's (ETM50E): AE bit 7 masks, WADA week/day, TSEL 0-4 = 4096/64/1/(1/60)/(1/3600) Hz, a 12-bit counter whose preset reads back, TF/UF /IRQ pulses of 122 us/7.57 ms, AF held; TI: not a TI part; the RX6110SA application manual was not read, the register and bit names are from TI Linux 6.12.57 rtc-rx6110.c; check: against Epson's RX6110SA application manual (alarm, fixed-cycle timer, time update interrupt sections), or on a TDA4VP88 board: set ALMIN to the next minute with AIE and read FLAG.AF and the /IRQ pin; TCOUNT0 5, TSEL 2, TE 1: TF after 5 s
 *
 * Backup cell (e.g. a BR-1225): property battery-ok. On (default): at
 * the first power-up VLF is 0 and the clock runs at QEMU's RTC time, as
 * if the cell had kept it while the board was off. Off: VLF is 1 (Linux:
 * "Voltage low, data loss detected", read_time -EINVAL until set_time) and
 * the clock runs from 2000-01-01 00:00:00. A machine reset (system_reset)
 * keeps the time and registers: the chip is battery backed.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bcd.h"
#include "qemu/cutils.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/i2c/i2c.h"
#include "hw/core/qdev-properties.h"
#include "hw/rtc/rx6110.h"
#include "migration/vmstate.h"
#include "system/rtc.h"
#include "system/system.h"
#include "qom/object.h"

#define RX6110_NREGS        0x80
#define R_SEC               0x10
#define R_WEEK              0x13
#define R_YEAR              0x16
#define R_ALMIN             0x18
#define R_ALHOUR            0x19
#define R_ALWD              0x1a
#define R_TC0               0x1b
#define R_TC1               0x1c
#define R_EXT               0x1d
#define R_FLAG              0x1e
#define R_CTRL              0x1f

#define AL_AE               BIT(7)
#define EXT_TSEL            0x07
#define EXT_WADA            BIT(3)
#define EXT_TE              BIT(4)
#define EXT_USEL            BIT(5)
#define FLAG_VLF            BIT(1)
#define FLAG_AF             BIT(3)
#define FLAG_TF             BIT(4)
#define FLAG_UF             BIT(5)
#define FLAG_MASK           (FLAG_VLF | FLAG_AF | FLAG_TF | FLAG_UF)
#define CTRL_TBKE           BIT(0)
#define CTRL_TBKON          BIT(1)
#define CTRL_TSTP           BIT(2)
#define CTRL_AIE            BIT(3)
#define CTRL_TIE            BIT(4)
#define CTRL_UIE            BIT(5)
#define CTRL_STOP           BIT(6)

#define RX6110_TIME_REGS    (R_YEAR - R_SEC + 1)
#define TRTN_NS             7570000     /* /IRQ pulse, update and timer */
#define TRTN_FAST_NS        122000      /* timer at 4096 Hz */
#define ALARM_CATCH_UP_MIN  (7 * 24 * 60)

OBJECT_DECLARE_SIMPLE_TYPE(RX6110State, RX6110)

struct RX6110State {
    I2CSlave parent_obj;

    uint8_t regs[RX6110_NREGS];
    uint8_t ptr;
    bool addr_byte;         /* the next byte written is the pointer */
    bool time_dirty;        /* time registers written in this transfer */
    bool powered;           /* first power-up done (battery keeps it) */
    int64_t offset;         /* seconds against rtc_clock */
    uint8_t wday_offset;
    bool battery_ok;        /* property */
    qemu_irq nirq;
    QEMUTimer *tick;        /* evaluates alarm/update while AIE or UIE */
    QEMUTimer *tc_timer;    /* fixed-cycle timer reaches zero */
    QEMUTimer *tf_release;
    QEMUTimer *uf_release;
    int64_t last_eval;      /* chip seconds of the last evaluation */
    bool tc_on;
    bool tf_irq;
    bool uf_irq;
};

static const uint8_t rx6110_time_mask[RX6110_TIME_REGS] = {
    0x7f, 0x7f, 0x3f, 0x7f, 0x3f, 0x1f, 0xff,
};

static bool rx6110_running(RX6110State *s)
{
    return !(s->regs[R_CTRL] & CTRL_STOP);
}

/* The chip's time in seconds since 1970 (its calendar, GMT) */
static int64_t rx6110_secs(RX6110State *s)
{
    struct tm tm;

    qemu_get_timedate(&tm, s->offset);
    return mktimegm(&tm);
}

static void rx6110_update_irq(RX6110State *s)
{
    uint8_t c = s->regs[R_CTRL];
    bool low = ((s->regs[R_FLAG] & FLAG_AF) && (c & CTRL_AIE)) ||
               (s->tf_irq && (c & CTRL_TIE)) ||
               (s->uf_irq && (c & CTRL_UIE));

    qemu_set_irq(s->nirq, !low);
}

static bool rx6110_alarm_match(RX6110State *s, int64_t t)
{
    uint8_t almin = s->regs[R_ALMIN], alhour = s->regs[R_ALHOUR];
    uint8_t alwd = s->regs[R_ALWD];
    time_t tt = t;
    struct tm tm;

    gmtime_r(&tt, &tm);
    if (!(almin & AL_AE) && (almin & 0x7f) != to_bcd(tm.tm_min)) {
        return false;
    }
    if (!(alhour & AL_AE) && (alhour & 0x3f) != to_bcd(tm.tm_hour)) {
        return false;
    }
    if (!(alwd & AL_AE)) {
        if (s->regs[R_EXT] & EXT_WADA) {
            return (alwd & 0x3f) == to_bcd(tm.tm_mday);
        }
        return alwd & 0x7f & (1 << ((tm.tm_wday + s->wday_offset) % 7));
    }
    return true;
}

/* Sees the second and minute carries since last_eval: UF and AF. */
static void rx6110_catch_up(RX6110State *s)
{
    int64_t t, m0, m1;
    bool minute;

    if (!rx6110_running(s)) {
        return;
    }
    t = rx6110_secs(s);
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
            if (rx6110_alarm_match(s, m * 60)) {
                s->regs[R_FLAG] |= FLAG_AF;
                break;
            }
        }
    }
    if (minute || !(s->regs[R_EXT] & EXT_USEL)) {
        s->regs[R_FLAG] |= FLAG_UF;
        if (s->regs[R_CTRL] & CTRL_UIE) {
            s->uf_irq = true;
            timer_mod_ns(s->uf_release,
                         qemu_clock_get_ns(rtc_clock) + TRTN_NS);
        }
    }
    s->last_eval = t;
    rx6110_update_irq(s);
}

static void rx6110_arm_tick(RX6110State *s)
{
    if ((s->regs[R_CTRL] & (CTRL_AIE | CTRL_UIE)) && rx6110_running(s)) {
        if (!timer_pending(s->tick)) {
            timer_mod_ns(s->tick, qemu_clock_get_ns(rtc_clock) +
                         NANOSECONDS_PER_SECOND);
        }
    } else {
        timer_del(s->tick);
    }
}

static void rx6110_tick_cb(void *opaque)
{
    RX6110State *s = opaque;

    rx6110_catch_up(s);
    rx6110_arm_tick(s);
}

/* One whole period of the fixed-cycle timer in ns; 0: it does not count */
static int64_t rx6110_tc_cycle(RX6110State *s)
{
    static const uint64_t hz_num[5] = { 1, 1, 1, 60, 3600 };
    static const uint64_t hz_den[5] = { 4096, 64, 1, 1, 1 };
    uint8_t ext = s->regs[R_EXT], c = s->regs[R_CTRL];
    unsigned tsel = ext & EXT_TSEL;
    uint32_t preset = s->regs[R_TC0] | ((s->regs[R_TC1] & 0x0f) << 8);

    if (!(ext & EXT_TE) || tsel > 4 || !preset) {
        return 0;
    }
    if ((c & CTRL_TBKE) ? (c & CTRL_TBKON) : (c & CTRL_TSTP)) {
        return 0;
    }
    if ((c & CTRL_STOP) && tsel != 0) {
        return 0;
    }
    return muldiv64(preset, NANOSECONDS_PER_SECOND * hz_num[tsel],
                    hz_den[tsel]);
}

/* (Re)starts the fixed-cycle timer from a whole period, or stops it */
static void rx6110_tc_restart(RX6110State *s)
{
    int64_t cycle = rx6110_tc_cycle(s);

    s->tc_on = cycle != 0;
    if (cycle) {
        timer_mod_ns(s->tc_timer, qemu_clock_get_ns(rtc_clock) + cycle);
    } else {
        timer_del(s->tc_timer);
    }
}

static void rx6110_tc_cb(void *opaque)
{
    RX6110State *s = opaque;
    int64_t cycle = rx6110_tc_cycle(s);
    int64_t now = qemu_clock_get_ns(rtc_clock);

    s->regs[R_FLAG] |= FLAG_TF;
    if (s->regs[R_CTRL] & CTRL_TIE) {
        s->tf_irq = true;
        timer_mod_ns(s->tf_release, now + ((s->regs[R_EXT] & EXT_TSEL) ?
                                           TRTN_NS : TRTN_FAST_NS));
    }
    if (cycle) {
        timer_mod_ns(s->tc_timer, now + cycle);     /* preset reloaded */
    }
    rx6110_update_irq(s);
}

static void rx6110_tf_release(void *opaque)
{
    RX6110State *s = opaque;

    s->tf_irq = false;
    rx6110_update_irq(s);
}

static void rx6110_uf_release(void *opaque)
{
    RX6110State *s = opaque;

    s->uf_irq = false;
    rx6110_update_irq(s);
}

/* Copies the counting clock into SEC..YEAR. */
static void rx6110_latch_time(RX6110State *s)
{
    struct tm tm;

    qemu_get_timedate(&tm, s->offset);
    s->regs[R_SEC] = to_bcd(tm.tm_sec);
    s->regs[R_SEC + 1] = to_bcd(tm.tm_min);
    s->regs[R_SEC + 2] = to_bcd(tm.tm_hour);
    s->regs[R_WEEK] = 1 << ((tm.tm_wday + s->wday_offset) % 7);
    s->regs[R_SEC + 4] = to_bcd(tm.tm_mday);
    s->regs[R_SEC + 5] = to_bcd(tm.tm_mon + 1);
    s->regs[R_YEAR] = to_bcd(tm.tm_year % 100);
}

/* Sets the clock from SEC..YEAR. */
static void rx6110_set_offset(RX6110State *s)
{
    struct tm tm = { 0 }, now;
    uint8_t week = s->regs[R_WEEK] & 0x7f;
    int wday;

    tm.tm_sec = from_bcd(s->regs[R_SEC] & 0x7f);
    tm.tm_min = from_bcd(s->regs[R_SEC + 1] & 0x7f);
    tm.tm_hour = from_bcd(s->regs[R_SEC + 2] & 0x3f);
    tm.tm_mday = from_bcd(s->regs[R_SEC + 4] & 0x3f);
    tm.tm_mon = from_bcd(s->regs[R_SEC + 5] & 0x1f) - 1;
    tm.tm_year = from_bcd(s->regs[R_YEAR]) + 100;
    if (!week || (week & (week - 1))) {
        qemu_log_mask(LOG_GUEST_ERROR, "rx6110: WEEK 0x%02x is not one bit\n",
                      s->regs[R_WEEK]);
    }
    wday = week ? ctz32(week) : 0;
    /*
     * qemu_timedate_diff() is against the host clock, qemu_get_timedate()
     * reads rtc_clock: subtract their difference (as tps6594.c does).
     */
    qemu_get_timedate(&now, 0);
    s->offset = qemu_timedate_diff(&tm) - qemu_timedate_diff(&now);
    qemu_get_timedate(&now, s->offset);
    s->wday_offset = (wday - now.tm_wday + 7) % 7;
    s->time_dirty = false;
    s->last_eval = rx6110_secs(s);      /* no carry across a new time */
}

static void rx6110_write(RX6110State *s, uint8_t reg, uint8_t val)
{
    uint8_t old = s->regs[reg];

    switch (reg) {
    case R_SEC ... R_YEAR:
        s->regs[reg] = val & rx6110_time_mask[reg - R_SEC];
        s->time_dirty = true;
        break;
    /* HW-VERIFY(board): on a TDA4VP88 board, the RX6110's FLAG register (1Eh) bits VLF (bit 1), AF (3), TF (4) and UF (5) are cleared by writing 0 and unchanged by writing 1, and bit 7 of the register address byte is ignored on I2C; TI: not a TI part; taken from how TI Linux 6.12.57 rtc-rx6110.c uses the chip and from memory of Epson's RX6110SA application manual, which was not read; check: against Epson's RX6110SA application manual (flag register and I2C access sections); or measure on a TDA4VP88 board: read register 0x1e of the RTC, write ffh and read, write 00h and read, and read register 0x90 against 0x10 */
    case R_FLAG:
        /* write 0 to clear, 1 keeps */
        s->regs[reg] = old & val & FLAG_MASK;
        if (!(val & FLAG_TF)) {
            s->tf_irq = false;
        }
        if (!(val & FLAG_UF)) {
            s->uf_irq = false;
        }
        rx6110_update_irq(s);
        break;
    case R_CTRL:
        s->regs[reg] = val;
        if (!(val & CTRL_TIE)) {
            s->tf_irq = false;
        }
        if (!(val & CTRL_UIE)) {
            s->uf_irq = false;
        }
        if ((old & CTRL_STOP) && !(val & CTRL_STOP)) {
            /* restarts from the registers, written or not */
            rx6110_set_offset(s);
        } else if (!(old & CTRL_STOP) && (val & CTRL_STOP)) {
            if (s->time_dirty) {
                rx6110_set_offset(s);
            }
            rx6110_latch_time(s);
        }
        if ((rx6110_tc_cycle(s) != 0) != s->tc_on) {
            rx6110_tc_restart(s);
        }
        rx6110_arm_tick(s);
        rx6110_update_irq(s);
        break;
    case R_EXT:
        s->regs[reg] = val;
        if (!(val & EXT_TE)) {
            s->tf_irq = false;
        }
        if (((old ^ val) & (EXT_TE | EXT_TSEL)) ||
            (rx6110_tc_cycle(s) != 0) != s->tc_on) {
            rx6110_tc_restart(s);
        }
        rx6110_update_irq(s);
        break;
    default:
        s->regs[reg] = val;
        break;
    }
}

static int rx6110_event(I2CSlave *i2c, enum i2c_event event)
{
    RX6110State *s = RX6110(i2c);

    switch (event) {
    case I2C_START_SEND:
        s->addr_byte = true;
        /* fall through */
    case I2C_START_RECV:
        if (rx6110_running(s) && !s->time_dirty) {
            rx6110_catch_up(s);
            rx6110_latch_time(s);
        }
        break;
    case I2C_FINISH:
        if (s->time_dirty && rx6110_running(s)) {
            rx6110_set_offset(s);
        }
        break;
    default:
        break;
    }
    return 0;
}

static uint8_t rx6110_recv(I2CSlave *i2c)
{
    RX6110State *s = RX6110(i2c);
    uint8_t val = s->regs[s->ptr];

    s->ptr = (s->ptr + 1) & (RX6110_NREGS - 1);
    return val;
}

static int rx6110_send(I2CSlave *i2c, uint8_t data)
{
    RX6110State *s = RX6110(i2c);

    if (s->addr_byte) {
        s->ptr = data & (RX6110_NREGS - 1);     /* bit 7 ignored */
        s->addr_byte = false;
        return 0;
    }
    rx6110_write(s, s->ptr, data);
    s->ptr = (s->ptr + 1) & (RX6110_NREGS - 1);
    return 0;
}

static void rx6110_reset_hold(Object *obj, ResetType type)
{
    RX6110State *s = RX6110(obj);
    struct tm tm = {
        .tm_year = 100, .tm_mon = 0, .tm_mday = 1, .tm_wday = 6,
    };

    s->ptr = 0;
    s->addr_byte = false;
    if (s->powered) {
        return;         /* battery backed: a board reset keeps the clock */
    }
    s->powered = true;
    /* HW-VERIFY(board): on a TDA4VP88 board, after a power-up with no charge in the backup cell the RX6110 reads VLF = 1 and 0 in every other register, with the calendar starting at 2000-01-01 00:00:00 (a Saturday), and with a good BR-1225 cell VLF stays 0 and the clock keeps the time across board power-off; TI: not a TI part; the power-up register contents are not known (Epson's RX6110SA application manual was not read), the model states zero; check: measure on a TDA4VP88 board: with the cell removed, power up and dump RTC registers 0x10 to 0x32 over I2C before any software sets the clock; with the cell fitted, power-cycle and read FLAG (1Eh) bit 1 and the time */
    memset(s->regs, 0, sizeof(s->regs));
    s->time_dirty = false;
    s->wday_offset = 0;
    if (s->battery_ok) {
        s->offset = 0;
    } else {
        s->regs[R_FLAG] = FLAG_VLF;
        s->regs[R_SEC + 4] = to_bcd(tm.tm_mday);
        s->regs[R_SEC + 5] = 1;
        s->regs[R_WEEK] = 1 << tm.tm_wday;
        rx6110_set_offset(s);
    }
    s->tf_irq = false;
    s->uf_irq = false;
    s->tc_on = false;
    timer_del(s->tick);
    timer_del(s->tc_timer);
    timer_del(s->tf_release);
    timer_del(s->uf_release);
    s->last_eval = rx6110_secs(s);
    rx6110_latch_time(s);
    rx6110_update_irq(s);
}

static void rx6110_realize(DeviceState *dev, Error **errp)
{
    RX6110State *s = RX6110(dev);

    qdev_init_gpio_out_named(dev, &s->nirq, "nirq", 1);
    s->tick = timer_new_ns(rtc_clock, rx6110_tick_cb, s);
    s->tc_timer = timer_new_ns(rtc_clock, rx6110_tc_cb, s);
    s->tf_release = timer_new_ns(rtc_clock, rx6110_tf_release, s);
    s->uf_release = timer_new_ns(rtc_clock, rx6110_uf_release, s);
}

static const VMStateDescription vmstate_rx6110 = {
    .name = TYPE_RX6110,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, RX6110State),
        VMSTATE_UINT8_ARRAY(regs, RX6110State, RX6110_NREGS),
        VMSTATE_UINT8(ptr, RX6110State),
        VMSTATE_BOOL(addr_byte, RX6110State),
        VMSTATE_BOOL(time_dirty, RX6110State),
        VMSTATE_BOOL(powered, RX6110State),
        VMSTATE_INT64(offset, RX6110State),
        VMSTATE_UINT8(wday_offset, RX6110State),
        VMSTATE_TIMER_PTR(tick, RX6110State),
        VMSTATE_TIMER_PTR(tc_timer, RX6110State),
        VMSTATE_TIMER_PTR(tf_release, RX6110State),
        VMSTATE_TIMER_PTR(uf_release, RX6110State),
        VMSTATE_INT64(last_eval, RX6110State),
        VMSTATE_BOOL(tc_on, RX6110State),
        VMSTATE_BOOL(tf_irq, RX6110State),
        VMSTATE_BOOL(uf_irq, RX6110State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rx6110_properties[] = {
    DEFINE_PROP_BOOL("battery-ok", RX6110State, battery_ok, true),
};

static void rx6110_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = rx6110_event;
    dc->realize = rx6110_realize;
    k->recv = rx6110_recv;
    k->send = rx6110_send;
    rc->phases.hold = rx6110_reset_hold;
    dc->vmsd = &vmstate_rx6110;
    dc->desc = "Epson RX6110 real-time clock (I2C)";
    device_class_set_props(dc, rx6110_properties);
}

static const TypeInfo rx6110_types[] = {
    {
        .name = TYPE_RX6110,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(RX6110State),
        .class_init = rx6110_class_init,
    },
};

DEFINE_TYPES(rx6110_types)
