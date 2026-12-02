/*
 * TI TMP1075 temperature sensor, I2C/SMBus interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - TI data sheet "TMP1075 Temperature Sensor With I2C and SMBus
 *   Interface in Industry Standard LM75 Form Factor and Pinout",
 *   SBOS854F (March 2018, revised June 2024), 49 pages). Section, table and
 *   figure numbers below are that data sheet's. The model is the
 *   TMP1075 "non-N" orderable (the one with a device ID register;
 *   Linux's "ti,tmp1075"), not the TMP1075N. Every register, reset value
 *   and behaviour here is from it unless a comment says "inferred",
 *   "reading" or "model choice".
 * - Linux drivers/hwmon/lm75.c (mainline v7.3 and TI 6.6/6.12; type
 *   tmp1075): what a driver does with it (byte reads and writes of the
 *   configuration register, 16-bit reads of 00h, 02h, 03h, the sample
 *   times 28/55/110/220 ms in R1:R0).
 * - No code taken from another model; the QOM "temperature" property is
 *   as hw/sensor/tmp105.c has it.
 *
 * What it does
 * ------------
 * An I2C target. The first byte of a write is the pointer register
 * (7.3.2.3, 7.3.2.4; reset 00h, P3:P0 used, P7:P4 are 0), kept until the
 * next write; the bytes after it go to the register it points to, the
 * most significant first (a single byte writes bits 15:8: the note in
 * 7.5.1.2 for the configuration register, inferred for the limits). A
 * read returns the register's most significant byte, then the least
 * (7.3.2.5.2); further bytes repeat the two (inferred).
 *
 * Registers (7.5 Table 7-5):
 *   00h TEMP  R   0000h  bits 15:4 the last conversion, two's complement,
 *                        0.0625 C per count; 0 C after reset until the
 *                        first conversion is complete (7.3.1)
 *   01h CFGR  R/W 00FFh  OS 15, R1:R0 14:13, F1:F0 12:11, POL 10, TM 9,
 *                        SD 8; bits 7:0 "not used", R/W, reset FFh
 *                        (Table 7-8). OS reads 0.
 *   02h LLIM  R/W 4B00h  low limit, 75 C; bits 3:0 R/W, not compared
 *   03h HLIM  R/W 5000h  high limit, 80 C; bits 3:0 R/W, not compared
 *   0Fh DIEID R   7500h
 * Pointer values 04h-0Eh are not in Table 7-5 nor elsewhere in the data
 * sheet (searched the whole text for "pointer" and each address): they
 * read 0000h and ignore writes, with LOG_GUEST_ERROR (inferred).
 *
 * Conversions (7.4): the sensed temperature is the QOM property
 * "temperature" in millidegrees Celsius (default 25000, model choice; it
 * is the board's, so a reset keeps it), rounded to 0.0625 C. In
 * continuous mode (SD 0) a conversion completes 5.5 ms (6.5: ADC
 * conversion time, typical) after power-up, reset, SD 1 -> 0 or a change
 * of R1:R0, and then every 27.5, 55, 110 or 220 ms (R1:R0, Table 7-8);
 * that the cycle restarts at those writes is inferred. SD 1 stops them
 * (a cycle under way is dropped: inferred) and a 1 written to OS while
 * SD is 1 makes one conversion, done 5.5 ms later (7.4.2); OS written
 * with SD 0 does nothing (inferred). The model runs its timer only while
 * a conversion can change something (TEMP, the fault count, ALERT) and
 * starts it again on the grid of the cycle when the temperature, a
 * register or ALERT changes, so the results are those of a free-running
 * converter.
 *
 * ALERT (7.4.4): the GPIO output "alert", the level of the open-drain
 * pin: active is 0 with POL 0 (reset), 1 with POL 1 (7.4.4.3). Each
 * conversion is compared with the limits (bits 15:4):
 * - comparator mode (TM 0, 7.4.4.1): active after F consecutive
 *   conversions at or above HLIM, inactive again after F consecutive
 *   below LLIM; F = 1, 2, 3, 4 for F1:F0 (Table 7-8);
 * - interrupt mode (TM 1, 7.4.4.2): active after F consecutive
 *   conversions at or above HLIM; it stays active until a read of any
 *   register, an SMBus alert response or a shutdown; then the compare is
 *   with LLIM (below, F times), and so on in turn.
 * A write of the configuration register's upper byte makes ALERT
 * inactive and clears the fault count and the interrupt history (7.4.4
 * "Any write to the TM bit ...": my reading is every write of the byte
 * that holds TM, not only a change of TM). With LLIM = 8000h and HLIM =
 * 7FF0h ALERT is disabled (7.4.4).
 *
 * SMBus alert (7.3.2.6): in interrupt mode with ALERT active the device
 * also answers a read at the alert response address 0001 100 with its
 * own address in bits 7:1 and, in bit 0, POL if HLIM caused the alert
 * and not-POL if LLIM did; ALERT then goes inactive. Otherwise it does
 * not acknowledge that address. Arbitration between several alerting
 * devices is not modelled: the first on the bus answers.
 *
 * General call (7.3.2.7): address 0000 000 with a second byte 06h
 * resets the registers to their power-up values.
 *
 * Not modelled: the address pins (the address is the board's), the bus
 * time-out (7.3.2.10), high-speed mode (7.3.2.8).
 */

/*
 * HW-VERIFY(tmp1075): every write of CFGR's upper byte clears ALERT, the fault count and its history; TI: SBOS854F 7.4.4 "Any write to the TM bit changes the ALERT pin to the non-active condition and clears the fault count" (unclear whether the value must change); check: hold the part above HLIM with ALERT active, rewrite CFGR with the same TM, watch ALERT
 * HW-VERIFY(tmp1075): pointer values 04h-0Eh read 0000h and ignore writes; TI: SBOS854F register map lists 00h-03h and 0Fh only; check: i2c read of pointers 4 to 0xe on the Aquila's part at 0x4f
 * HW-VERIFY(tmp1075): a one-byte write to LLIM or HLIM sets the upper byte and keeps the lower; TI: 7.5.1.2 states it for CFGR only; check: write one byte to pointer 2, read both back
 * HW-VERIFY(tmp1075): the conversion cycle restarts when SD goes 1 to 0 and when R1:R0 change, a cycle under way is dropped at SD 1, the first conversion ends 5.5 ms after power-up, OS written with SD 0 does nothing; TI: gives the conversion time and rates, not the restart points; check: scope the supply current or poll TEMP at 1 ms steps after each write
 * HW-VERIFY(tmp1075): a third data byte in one write is ignored and further read bytes repeat the two; TI: silent; check: a three-byte write to pointer 3, then read it back; a four-byte read of pointer 0
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "hw/i2c/i2c.h"
#include "hw/core/irq.h"
#include "hw/sensor/tmp1075.h"
#include "migration/vmstate.h"
#include "qom/object.h"

/* 7.5 Table 7-5 */
#define R_TEMP              0x00
#define R_CFGR              0x01
#define R_LLIM              0x02
#define R_HLIM              0x03
#define R_DIEID             0x0f

/* 7.5.1.2 Figure 7-12, in the upper byte */
#define CFG_SD              BIT(0)
#define CFG_TM              BIT(1)
#define CFG_POL             BIT(2)
#define CFG_F_SHIFT         3
#define CFG_R_SHIFT         5
#define CFG_OS              BIT(7)

#define CFGR_RESET          0x00ff
#define LLIM_RESET          0x4b00
#define HLIM_RESET          0x5000
#define DIEID_VALUE         0x7500
/* 7.4.4: the rail values that disable ALERT */
#define LLIM_RAIL           0x8000
#define HLIM_RAIL           0x7ff0

/* 6.5 "ADC Conversion time", typical; 7.4.3 */
#define CONV_NS             5500000
#define DEFAULT_MC          25000

OBJECT_DECLARE_SIMPLE_TYPE(TMP1075State, TMP1075)

struct TMP1075State {
    I2CSlave parent_obj;

    uint8_t ptr;
    uint16_t temp;
    uint16_t cfgr;          /* OS never stored */
    uint16_t llim;
    uint16_t hlim;

    uint8_t len;            /* bytes of this transfer */
    bool general_call;      /* this transfer is to address 0000 000 */
    bool ara;               /* this transfer is to the alert response */

    uint8_t faults;         /* consecutive conversions over the limit */
    bool alert;             /* ALERT active */
    bool detect_low;        /* interrupt mode: next compare is with LLIM */
    bool cause_high;        /* interrupt mode: HLIM caused the alert */

    int64_t grid_ns;        /* start of the continuous cycle */
    bool oneshot;           /* a one-shot conversion is under way */
    QEMUTimer *conv;
    qemu_irq alert_pin;

    int32_t temperature;    /* property, millidegrees C */
};

static uint8_t tmp1075_cfg(TMP1075State *s)
{
    return s->cfgr >> 8;
}

/* Table 7-8 R[1:0], in nanoseconds */
static int64_t tmp1075_period(TMP1075State *s)
{
    static const int64_t period[4] = {
        27500000, 55000000, 110000000, 220000000,
    };

    return period[(tmp1075_cfg(s) >> CFG_R_SHIFT) & 3];
}

/* 7.4.4.3 */
static void tmp1075_update_pin(TMP1075State *s)
{
    bool pol = tmp1075_cfg(s) & CFG_POL;

    qemu_set_irq(s->alert_pin, s->alert ? pol : !pol);
}

/* 7.3.1 Table 7-1: millidegrees to the 12-bit result in bits 15:4 */
static uint16_t tmp1075_sample(TMP1075State *s)
{
    int32_t n = s->temperature * 16;

    n = (n >= 0 ? n + 500 : n - 500) / 1000;
    n = MAX(-2048, MIN(n, 2047));
    return (uint16_t)(n << 4);
}

/* One conversion result and its compare (7.4.4) */
static void tmp1075_convert(TMP1075State *s)
{
    int faultq = ((tmp1075_cfg(s) >> CFG_F_SHIFT) & 3) + 1;
    int t, lo, hi;
    bool over;

    s->temp = tmp1075_sample(s);
    t = (int16_t)s->temp >> 4;
    lo = (int16_t)s->llim >> 4;
    hi = (int16_t)s->hlim >> 4;

    if ((s->llim & 0xfff0) == LLIM_RAIL && (s->hlim & 0xfff0) == HLIM_RAIL) {
        s->faults = 0;
        s->alert = false;
    } else if (!(tmp1075_cfg(s) & CFG_TM)) {
        over = s->alert ? t < lo : t >= hi;
        if (!over) {
            s->faults = 0;
        } else if (++s->faults >= faultq) {
            s->alert = !s->alert;
            s->faults = 0;
        }
    } else if (!s->alert) {
        /* while active nothing is compared: "After the ALERT pin is
         * cleared, the device starts to compare ... with the TLOW" */
        over = s->detect_low ? t < lo : t >= hi;
        if (!over) {
            s->faults = 0;
        } else if (++s->faults >= faultq) {
            s->alert = true;
            s->cause_high = !s->detect_low;
            s->detect_low = !s->detect_low;
            s->faults = 0;
        }
    }
    tmp1075_update_pin(s);
}

/*
 * Starts the conversion timer for the next result of the continuous
 * cycle, if it is not running: called when something a conversion
 * depends on has changed.
 */
static void tmp1075_kick(TMP1075State *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t first = s->grid_ns + CONV_NS, period = tmp1075_period(s);
    int64_t next = first;

    if ((tmp1075_cfg(s) & CFG_SD) || timer_pending(s->conv)) {
        return;
    }
    if (now >= first) {
        next = first + ((now - first) / period + 1) * period;
    }
    timer_mod_ns(s->conv, next);
}

static void tmp1075_conv_done(void *opaque)
{
    TMP1075State *s = opaque;
    uint16_t temp = s->temp;
    uint8_t faults = s->faults;
    bool alert = s->alert, detect_low = s->detect_low;

    tmp1075_convert(s);
    if (s->oneshot) {
        s->oneshot = false;         /* back to shutdown (7.4.2) */
        return;
    }
    /* the next one can only differ if this one changed something */
    if (temp != s->temp || faults != s->faults || alert != s->alert ||
        detect_low != s->detect_low) {
        tmp1075_kick(s);
    }
}

/* Interrupt mode: a read, an alert response or a shutdown (7.4.4.2) */
static void tmp1075_clear_alert(TMP1075State *s)
{
    if ((tmp1075_cfg(s) & CFG_TM) && s->alert) {
        s->alert = false;
        s->faults = 0;
        tmp1075_update_pin(s);
        tmp1075_kick(s);
    }
}

/* The upper byte of CFGR, with all the function bits */
static void tmp1075_write_cfg(TMP1075State *s, uint8_t val)
{
    uint8_t old = tmp1075_cfg(s);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    s->cfgr = (s->cfgr & 0x00ff) | ((val & ~CFG_OS) << 8);

    /* 7.4.4 "Any write to the TM bit ..." (see the header) */
    s->alert = false;
    s->faults = 0;
    s->detect_low = false;
    s->cause_high = false;

    if (val & CFG_SD) {
        if (!(old & CFG_SD)) {
            timer_del(s->conv);         /* continuous cycle stops */
            s->oneshot = false;
        }
        if ((val & CFG_OS) && !s->oneshot) {    /* 7.4.2 */
            s->oneshot = true;
            timer_mod_ns(s->conv, now + CONV_NS);
        }
    } else {
        if ((old & CFG_SD) ||
            ((old ^ val) & (3 << CFG_R_SHIFT))) {
            s->oneshot = false;
            timer_del(s->conv);
            s->grid_ns = now;
        }
        tmp1075_kick(s);
    }
    tmp1075_update_pin(s);
}

static void tmp1075_write(TMP1075State *s, int idx, uint8_t val)
{
    uint16_t *lim;

    if (idx > 1) {
        return;         /* a third byte: not in the data sheet (inferred) */
    }
    switch (s->ptr) {
    case R_CFGR:
        if (idx == 0) {
            tmp1075_write_cfg(s, val);
        } else {
            s->cfgr = (s->cfgr & 0xff00) | val; /* "not used", R/W */
        }
        break;
    case R_LLIM:
    case R_HLIM:
        lim = s->ptr == R_LLIM ? &s->llim : &s->hlim;
        if (idx == 0) {
            *lim = (*lim & 0x00ff) | (val << 8);
        } else {
            *lim = (*lim & 0xff00) | val;
        }
        tmp1075_kick(s);
        break;
    case R_TEMP:
    case R_DIEID:
        qemu_log_mask(LOG_GUEST_ERROR, "tmp1075: write to read-only "
                      "register 0x%02x\n", s->ptr);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "tmp1075: write to pointer 0x%02x, "
                      "no register (Table 7-5)\n", s->ptr);
        break;
    }
}

static uint16_t tmp1075_read(TMP1075State *s)
{
    switch (s->ptr) {
    case R_TEMP:
        return s->temp;
    case R_CFGR:
        return s->cfgr;         /* OS reads 0 (Table 7-8) */
    case R_LLIM:
        return s->llim;
    case R_HLIM:
        return s->hlim;
    case R_DIEID:
        return DIEID_VALUE;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "tmp1075: read at pointer 0x%02x, "
                      "no register (Table 7-5)\n", s->ptr);
        return 0;
    }
}

/* Power-up, reset and the general-call reset (7.3.2.7) */
static void tmp1075_power_up(TMP1075State *s)
{
    s->ptr = 0;
    s->temp = 0;
    s->cfgr = CFGR_RESET;
    s->llim = LLIM_RESET;
    s->hlim = HLIM_RESET;
    s->faults = 0;
    s->alert = false;
    s->detect_low = false;
    s->cause_high = false;
    s->oneshot = false;
    timer_del(s->conv);
    s->grid_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    tmp1075_update_pin(s);
    tmp1075_kick(s);
}

static int tmp1075_event(I2CSlave *i2c, enum i2c_event event)
{
    TMP1075State *s = TMP1075(i2c);
    I2CBus *bus = I2C_BUS(qdev_get_parent_bus(DEVICE(i2c)));

    switch (event) {
    case I2C_START_SEND:
        s->general_call = bus->broadcast;
        if (s->ara && !s->general_call) {
            return 1;           /* the alert response is a read */
        }
        s->len = 0;
        break;
    case I2C_START_RECV:
        s->general_call = bus->broadcast;
        s->len = 0;
        break;
    default:
        break;
    }
    return 0;
}

static uint8_t tmp1075_recv(I2CSlave *i2c)
{
    TMP1075State *s = TMP1075(i2c);
    uint16_t val;
    uint8_t ret;

    if (s->general_call) {
        return 0xff;
    }
    if (s->ara) {
        /* 7.3.2.6 */
        bool pol = tmp1075_cfg(s) & CFG_POL;

        ret = (i2c->address << 1) | (s->cause_high ? pol : !pol);
        tmp1075_clear_alert(s);
        s->ara = false;
        return ret;
    }
    val = tmp1075_read(s);
    ret = (s->len++ & 1) ? val & 0xff : val >> 8;
    tmp1075_clear_alert(s);     /* "a read of any register" */
    return ret;
}

static int tmp1075_send(I2CSlave *i2c, uint8_t data)
{
    TMP1075State *s = TMP1075(i2c);

    if (s->general_call) {
        if (s->len == 0 && data == 0x06) {
            tmp1075_power_up(s);
        }
        s->len = 1;
        return 0;
    }
    if (s->len == 0) {
        s->ptr = data & 0x0f;   /* Table 7-4: P7:P4 are 0 */
    } else {
        tmp1075_write(s, s->len - 1, data);
    }
    if (s->len < 0xff) {
        s->len++;
    }
    return 0;
}

static bool tmp1075_match_and_add(I2CSlave *candidate, uint8_t address,
                                  bool broadcast, I2CNodeList *current_devs)
{
    TMP1075State *s = TMP1075(candidate);
    bool ara = !broadcast && address == TMP1075_SMBUS_ARA &&
               candidate->address != TMP1075_SMBUS_ARA &&
               (tmp1075_cfg(s) & CFG_TM) && s->alert;
    I2CNode *node;

    if (candidate->address != address && !broadcast && !ara) {
        return false;
    }
    s->ara = ara;
    node = g_new(struct I2CNode, 1);
    node->elt = candidate;
    QLIST_INSERT_HEAD(current_devs, node, next);
    return true;
}

static void tmp1075_get_temperature(Object *obj, Visitor *v,
                                    const char *name, void *opaque,
                                    Error **errp)
{
    TMP1075State *s = TMP1075(obj);
    int64_t value = s->temperature;

    visit_type_int(v, name, &value, errp);
}

static void tmp1075_set_temperature(Object *obj, Visitor *v,
                                    const char *name, void *opaque,
                                    Error **errp)
{
    TMP1075State *s = TMP1075(obj);
    int64_t temp;

    if (!visit_type_int(v, name, &temp, errp)) {
        return;
    }
    /* Table 7-1: the result's range is -128 C to 127.9375 C */
    if (temp > 127937 || temp < -128000) {
        error_setg(errp, "value %" PRId64 " millidegrees C is out of range "
                   "(-128000 to 127937)", temp);
        return;
    }
    s->temperature = temp;
    if (s->conv) {
        tmp1075_kick(s);
    }
}

static void tmp1075_reset_hold(Object *obj, ResetType type)
{
    TMP1075State *s = TMP1075(obj);

    s->len = 0;
    s->general_call = false;
    s->ara = false;
    tmp1075_power_up(s);
}

static void tmp1075_realize(DeviceState *dev, Error **errp)
{
    TMP1075State *s = TMP1075(dev);

    s->conv = timer_new_ns(QEMU_CLOCK_VIRTUAL, tmp1075_conv_done, s);
    qdev_init_gpio_out_named(dev, &s->alert_pin, "alert", 1);
}

static void tmp1075_unrealize(DeviceState *dev)
{
    TMP1075State *s = TMP1075(dev);

    timer_free(s->conv);
    s->conv = NULL;
}

static void tmp1075_initfn(Object *obj)
{
    TMP1075State *s = TMP1075(obj);

    s->temperature = DEFAULT_MC;
    object_property_add(obj, "temperature", "int", &int_type_info,
                        tmp1075_get_temperature,
                        tmp1075_set_temperature, NULL, NULL);
    object_property_set_description(obj, "temperature",
                                    "Temperature, in millidegrees Celsius");
}

static const VMStateDescription vmstate_tmp1075 = {
    .name = TYPE_TMP1075,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TMP1075State),
        VMSTATE_UINT8(ptr, TMP1075State),
        VMSTATE_UINT16(temp, TMP1075State),
        VMSTATE_UINT16(cfgr, TMP1075State),
        VMSTATE_UINT16(llim, TMP1075State),
        VMSTATE_UINT16(hlim, TMP1075State),
        VMSTATE_UINT8(len, TMP1075State),
        VMSTATE_BOOL(general_call, TMP1075State),
        VMSTATE_BOOL(ara, TMP1075State),
        VMSTATE_UINT8(faults, TMP1075State),
        VMSTATE_BOOL(alert, TMP1075State),
        VMSTATE_BOOL(detect_low, TMP1075State),
        VMSTATE_BOOL(cause_high, TMP1075State),
        VMSTATE_INT64(grid_ns, TMP1075State),
        VMSTATE_BOOL(oneshot, TMP1075State),
        VMSTATE_TIMER_PTR(conv, TMP1075State),
        VMSTATE_INT32(temperature, TMP1075State),
        VMSTATE_END_OF_LIST()
    }
};

static void tmp1075_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->event = tmp1075_event;
    k->recv = tmp1075_recv;
    k->send = tmp1075_send;
    k->match_and_add = tmp1075_match_and_add;
    rc->phases.hold = tmp1075_reset_hold;
    dc->realize = tmp1075_realize;
    dc->unrealize = tmp1075_unrealize;
    dc->vmsd = &vmstate_tmp1075;
    dc->desc = "TI TMP1075 temperature sensor (I2C/SMBus)";
}

static const TypeInfo tmp1075_types[] = {
    {
        .name = TYPE_TMP1075,
        .parent = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TMP1075State),
        .instance_init = tmp1075_initfn,
        .class_init = tmp1075_class_init,
    },
};

DEFINE_TYPES(tmp1075_types)
