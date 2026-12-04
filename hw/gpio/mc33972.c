/*
 * NXP MC33972 multiple switch detection interface with suppressed wake-up
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Written from NXP's MC33972 data sheet (Rev. 20, 8/2023): the functional
 * pin description, Normal and Sleep modes, and Tables 6-20.
 *
 * An SPI secondary on an SSI bus: -device mc33972,bus=<spi bus>,cs=<N>.
 * Chip select is active low (CS).
 *
 * Inputs (GPIO in): named "sg" 0-13 are SG0-SG13, named "sp" 0-7 are
 * SP0-SP7; a high level is a closed switch, whatever the SP input's
 * switch-to-battery or switch-to-ground setting ("regardless of the
 * setting, when the SPn input switch is closed a logic [1] will be placed
 * in the serial output response register"). Named "wake-in" 0 is the
 * WAKE pin's input side: a falling edge wakes the device from Sleep.
 * Outputs (GPIO out): named "int" 0 is the INT pin, high when idle (the
 * pull-up), low while an interrupt is signalled; named "wake" 0 is the
 * WAKE pin's output side, low in Normal mode and high in Sleep mode.
 *
 * The frame (Tables 6-15):
 * - 24 bits, MSB first: a command byte and 16 setting bits. Bits shift
 *   through one 24-bit register, SI in and SO out, so devices may be
 *   chained (a 48-bit frame for two). QEMU's SSI bus carries a byte per
 *   transfer here (the SPI controller sends the frame as bytes, MSB first,
 *   chip select held). When CS rises after a whole number of 24-bit words,
 *   the last 24 bits are the command; any other count changes nothing.
 * - SO: the switch status latched on the falling edge of CS (Table 17):
 *   bit 23 thermal flag, bit 22 INT flag, bits 21-14 SP7-SP0, bits 13-0
 *   SG13-SG0, 1 = closed; the input the analog command selects reads 0.
 * - Commands: 0x00 switch status, 0x01 settings, 0x02/0x03 wake-up /
 *   interrupt SP/SG, 0x04/0x05 metallic SP/SG, 0x06 analog, 0x07/0x08
 *   wetting current timer SP/SG, 0x09/0x0a tri-state SP/SG, 0x0b
 *   calibration, 0x0c sleep, 0x7f reset (to the power-on values). Any
 *   other command byte is ignored.
 * - INT: a change of state on an input whose wake-up / interrupt bit is
 *   set pulls INT low in Normal mode. The INT flag in SO is INT's state
 *   latched on the falling edge of CS. The rising edge of CS releases INT,
 *   unless such a change came while CS was low.
 * - Sleep: entered only by the sleep command, its bits 5-3 the interrupt
 *   timer (32 ms x 2^n, 111 = none, Table 19) and bits 2-0 the scan timer
 *   (000 = no scan, else 1 ms x 2^(n-1), Table 20). Registers are kept.
 *   At each scan the inputs whose wake-up bit is set are compared with
 *   their state at the sleep command: a difference gives an interrupt and
 *   Normal mode. The interrupt timer's expiry gives an interrupt and
 *   Normal mode. A falling edge of CS or of the WAKE input gives Normal
 *   mode with no interrupt. The timers do not run in Normal mode.
 *
 * The MC33975 (type mc33975, MC33975 data sheet Rev 12.0, 08/2023) has
 * the same pins, commands and registers. It differs in:
 * - SO bit 22 is the reset flag (Table 17, "RST flg"): 1 after power-on or
 *   the reset command, cleared on the rising edge of CS.
 * - Its switch-to-ground (pull-up) currents are 32 mA wetting and 4.0 mA
 *   sustain, where the MC33972 has 16 mA and 2.0 mA; its switch-to-battery
 *   (pull-down) currents are 16 mA and 2.0 mA on both. The analog command's
 *   bits 6-5 select the larger (10) or smaller (01) pull-up current.
 *
 * Properties (read only) sg0-current-ua .. sg13-current-ua and
 * sp0-current-ua .. sp7-current-ua: the current each input is programmed
 * to, in microamps, positive a pull-up (source), negative a pull-down
 * (sink), 0 high impedance. An input the analog command selects has the
 * pull-up its bits 6-5 give (00 and 11 high impedance); else a tri-state
 * input has none; else an SP input set to switch-to-battery sinks, the
 * others source, the wetting current when its metallic bit is 1, the
 * sustain current when 0.
 *
 * Not modelled: analog levels (the 4.0 V thresholds, wetting and sustain
 * currents as they flow: the wetting current timer's 20 ms, the pulsed
 * currents in Sleep; the AMUX voltage), the calibration pulse (the timers are
 * exact), temperature (the thermal flag stays 0), VDD removal, the
 * falling edge of INT as a wake-up input, and the 125 us scan window (the
 * inputs are compared at the scan timer's expiry).
 */

#include "qemu/osdep.h"
#include "hw/gpio/mc33972.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/visitor.h"
#include "trace.h"

#define CMD_STATUS          0x00
#define CMD_SETTINGS        0x01
#define CMD_WAKE_SP         0x02
#define CMD_WAKE_SG         0x03
#define CMD_METALLIC_SP     0x04
#define CMD_METALLIC_SG     0x05
#define CMD_ANALOG          0x06
#define CMD_TIMER_SP        0x07
#define CMD_TIMER_SG        0x08
#define CMD_TRI_SP          0x09
#define CMD_TRI_SG          0x0a
#define CMD_CALIBRATION     0x0b
#define CMD_SLEEP           0x0c
#define CMD_RESET           0x7f

#define SO_THERM_FLG        (1u << 23)
#define SO_INT_FLG          (1u << 22)
#define SP_SHIFT            MC33972_NUM_SG
#define SG_MASK             0x3fffu
#define SP_MASK             0xffu
#define ANALOG_MASK         0x7fu
#define ANALOG_CHANNEL      0x1fu
#define FRAME_BITS          24

/* the wake-up / interrupt enables, in the inputs' bit order */
static uint32_t mc33972_wake_mask(MC33972State *s)
{
    return (uint32_t)s->wake_sp << SP_SHIFT | s->wake_sg;
}

static void mc33972_update_pins(MC33972State *s)
{
    trace_mc33972_pins(s->int_low, s->sleep);
    qemu_set_irq(s->int_out, !s->int_low);
    qemu_set_irq(s->wake_out, s->sleep);
}

static void mc33972_interrupt(MC33972State *s)
{
    s->int_low = true;
    if (s->cs_low) {
        s->change_in_cs = true;
    }
    mc33972_update_pins(s);
}

/* Normal mode: the sleep timers stop (data sheet: "disabled in Normal") */
static void mc33972_wake(MC33972State *s)
{
    s->sleep = false;
    timer_del(s->int_timer);
    timer_del(s->scan_timer);
    mc33972_update_pins(s);
}

static int64_t mc33972_int_period_ns(MC33972State *s)
{
    unsigned n = extract32(s->sleep_cfg, 3, 3);

    return n == 7 ? 0 : ((int64_t)32 * SCALE_MS) << n;
}

static int64_t mc33972_scan_period_ns(MC33972State *s)
{
    unsigned n = extract32(s->sleep_cfg, 0, 3);

    return n == 0 ? 0 : (int64_t)SCALE_MS << (n - 1);
}

static void mc33972_arm_scan(MC33972State *s)
{
    int64_t p = mc33972_scan_period_ns(s);

    if (p) {
        timer_mod(s->scan_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + p);
    }
}

static void mc33972_int_timer(void *opaque)
{
    MC33972State *s = opaque;

    if (!s->sleep) {
        return;
    }
    trace_mc33972_wake("interrupt timer");
    mc33972_wake(s);
    mc33972_interrupt(s);
}

static void mc33972_scan_timer(void *opaque)
{
    MC33972State *s = opaque;
    uint32_t mask = mc33972_wake_mask(s);

    if (!s->sleep) {
        return;
    }
    if ((s->inputs ^ s->sleep_inputs) & mask) {
        trace_mc33972_wake("switch change at scan");
        mc33972_wake(s);
        mc33972_interrupt(s);
        return;
    }
    mc33972_arm_scan(s);
}

static void mc33972_por(MC33972State *s)
{
    s->settings = SP_MASK;          /* switch-to-battery */
    s->wake_sp = SP_MASK;           /* all inputs wake-up */
    s->wake_sg = SG_MASK;
    s->metallic_sp = SP_MASK;       /* wetting current on (16 mA) */
    s->metallic_sg = SG_MASK;
    s->timer_sp = SP_MASK;          /* wetting current timer on */
    s->timer_sg = SG_MASK;
    s->tri_sp = SP_MASK;            /* all inputs tri-state */
    s->tri_sg = SG_MASK;
    s->analog = 0;                  /* no channel selected */
    s->sleep_cfg = 0;
    s->calibrated = false;
    s->rst_flg = true;
    s->sleep = false;
    timer_del(s->int_timer);
    timer_del(s->scan_timer);
}

/* SO (Table 17), latched when CS falls */
static uint32_t mc33972_status(MC33972State *s)
{
    uint32_t word = s->inputs;
    unsigned ch = s->analog & ANALOG_CHANNEL;

    /* Table 12: 1-14 SG0-SG13, 15-22 SP0-SP7; the selected one reads 0 */
    if (ch >= 1 && ch <= MC33972_NUM_SG + MC33972_NUM_SP) {
        word &= ~(1u << (ch - 1));
    }
    /* bit 22: the INT flag, on the MC33975 the reset flag */
    if (MC33972_GET_CLASS(s)->so_reset_flag ? s->rst_flg : s->int_low) {
        word |= SO_INT_FLG;
    }
    return word;
}

static void mc33972_command(MC33972State *s, uint32_t word)
{
    uint8_t cmd = word >> 16;
    uint16_t data = word & 0xffff;

    trace_mc33972_command(word);
    switch (cmd) {
    case CMD_STATUS:
        break;
    case CMD_SETTINGS:
        s->settings = data & SP_MASK;
        break;
    case CMD_WAKE_SP:
        s->wake_sp = data & SP_MASK;
        break;
    case CMD_WAKE_SG:
        s->wake_sg = data & SG_MASK;
        break;
    case CMD_METALLIC_SP:
        s->metallic_sp = data & SP_MASK;
        break;
    case CMD_METALLIC_SG:
        s->metallic_sg = data & SG_MASK;
        break;
    case CMD_ANALOG:
        /*
         * HW-VERIFY(mc33972-analog): channel codes 10111-11111 select no
         * input; TI: Table 12 lists 00000-10110 only; check: send analog
         * 0x1f on a board and read SO with every switch closed.
         */
        s->analog = data & ANALOG_MASK;
        break;
    case CMD_TIMER_SP:
        s->timer_sp = data & SP_MASK;
        break;
    case CMD_TIMER_SG:
        s->timer_sg = data & SG_MASK;
        break;
    case CMD_TRI_SP:
        s->tri_sp = data & SP_MASK;
        break;
    case CMD_TRI_SG:
        s->tri_sg = data & SG_MASK;
        break;
    case CMD_CALIBRATION:
        s->calibrated = true;
        break;
    case CMD_SLEEP:
        s->sleep_cfg = data & 0x3f;
        s->sleep = true;
        s->sleep_inputs = s->inputs;
        trace_mc33972_sleep(s->sleep_cfg);
        if (mc33972_int_period_ns(s)) {
            timer_mod(s->int_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      mc33972_int_period_ns(s));
        }
        /*
         * HW-VERIFY(mc33972-noscan): scan timer 000 means no switch input
         * wakes the device; TI: "000 (no period)", "No Scan"; check: sleep
         * with scan 000 and an enabled input changed, watch WAKE.
         */
        mc33972_arm_scan(s);
        mc33972_update_pins(s);
        break;
    case CMD_RESET:
        mc33972_por(s);
        mc33972_update_pins(s);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "mc33972: unknown command 0x%06x\n",
                      word);
        break;
    }
}

static int mc33972_set_cs(SSIPeripheral *dev, bool level)
{
    MC33972State *s = MC33972(dev);

    if (!level) {
        /* CS falls: a wake-up from Sleep, then SO latched */
        s->cs_low = true;
        s->change_in_cs = false;
        if (s->sleep) {
            trace_mc33972_wake("chip select");
            mc33972_wake(s);
        }
        s->shift = mc33972_status(s);
        s->nbits = 0;
        trace_mc33972_answer(s->shift);
        return 0;
    }
    /*
     * CS rises: the reset flag clears (on a rising edge only, not when the
     * controller deasserts an idle CS at its reset), the command acts, INT
     * is released
     */
    if (s->cs_low) {
        s->rst_flg = false;
    }
    s->cs_low = false;
    if (s->nbits && s->nbits % FRAME_BITS == 0) {
        mc33972_command(s, s->shift & 0xffffff);
    } else if (s->nbits) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mc33972: frame of %u bits dropped\n", s->nbits);
    }
    s->nbits = 0;
    if (!s->change_in_cs && s->int_low) {
        s->int_low = false;
        mc33972_update_pins(s);
    }
    s->change_in_cs = false;
    return 0;
}

static uint32_t mc33972_transfer(SSIPeripheral *dev, uint32_t val)
{
    MC33972State *s = MC33972(dev);
    uint32_t out = (s->shift >> 16) & 0xff;

    s->shift = ((s->shift << 8) | (val & 0xff)) & 0xffffff;
    s->nbits += 8;
    return out;
}

static void mc33972_set_input(MC33972State *s, int bit, int level)
{
    uint32_t old = s->inputs;

    s->inputs = deposit32(s->inputs, bit, 1, level != 0);
    if (s->inputs == old) {
        return;
    }
    trace_mc33972_inputs(s->inputs);
    /* in Sleep the inputs are read only at the scan */
    if (!s->sleep && (mc33972_wake_mask(s) & (1u << bit))) {
        mc33972_interrupt(s);
    }
}

static void mc33972_set_sg(void *opaque, int n, int level)
{
    mc33972_set_input(opaque, n, level);
}

static void mc33972_set_sp(void *opaque, int n, int level)
{
    mc33972_set_input(opaque, SP_SHIFT + n, level);
}

static void mc33972_set_wake_in(void *opaque, int n, int level)
{
    MC33972State *s = opaque;
    bool fell = s->wake_in && !level;

    s->wake_in = level != 0;
    if (fell && s->sleep) {
        trace_mc33972_wake("WAKE pin");
        mc33972_wake(s);
    }
}

/* the programmed current of input bit (SG n = n, SP n = 14 + n), in uA */
static int32_t mc33972_current_ua(MC33972State *s, unsigned bit)
{
    MC33972Class *k = MC33972_GET_CLASS(s);
    bool sp = bit >= SP_SHIFT;
    unsigned n = sp ? bit - SP_SHIFT : bit;
    bool metallic;

    if ((s->analog & ANALOG_CHANNEL) == bit + 1) {
        /*
         * HW-VERIFY(mc33972-analog-current): the analog command's current
         * holds on a tri-state input; TI: "regardless of the metallic
         * command setting" is said of tri-state only; check: tri-state
         * SG0, select it as analog at 10, measure the current on SG0.
         */
        switch (extract32(s->analog, 5, 2)) {
        case 1:
            return k->sus_up_ua;
        case 2:
            return k->wet_up_ua;
        default:
            return 0;       /* 00 and the not-allowed 11: high impedance */
        }
    }
    if (sp ? extract32(s->tri_sp, n, 1) : extract32(s->tri_sg, n, 1)) {
        return 0;
    }
    metallic = sp ? extract32(s->metallic_sp, n, 1)
                  : extract32(s->metallic_sg, n, 1);
    if (sp && extract32(s->settings, n, 1)) {
        return -(metallic ? k->wet_down_ua : k->sus_down_ua);
    }
    return metallic ? k->wet_up_ua : k->sus_up_ua;
}

static void mc33972_get_current(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    int32_t ua = mc33972_current_ua(MC33972(obj), (uintptr_t)opaque);

    visit_type_int32(v, name, &ua, errp);
}

/* power-on: Normal mode, the registers at their defaults, INT high */
static void mc33972_reset(DeviceState *dev)
{
    MC33972State *s = MC33972(dev);

    mc33972_por(s);
    s->int_low = false;
    s->cs_low = false;
    s->change_in_cs = false;
    s->wake_in = true;      /* the pull-up */
    s->shift = 0;
    s->nbits = 0;
    mc33972_update_pins(s);
}

static void mc33972_realize(SSIPeripheral *dev, Error **errp)
{
    MC33972State *s = MC33972(dev);

    qdev_init_gpio_in_named(DEVICE(dev), mc33972_set_sg, "sg",
                            MC33972_NUM_SG);
    qdev_init_gpio_in_named(DEVICE(dev), mc33972_set_sp, "sp",
                            MC33972_NUM_SP);
    qdev_init_gpio_in_named(DEVICE(dev), mc33972_set_wake_in, "wake-in", 1);
    qdev_init_gpio_out_named(DEVICE(dev), &s->int_out, "int", 1);
    qdev_init_gpio_out_named(DEVICE(dev), &s->wake_out, "wake", 1);
    s->int_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc33972_int_timer, s);
    s->scan_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc33972_scan_timer, s);
}

static const VMStateDescription vmstate_mc33972 = {
    .name = TYPE_MC33972,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, MC33972State),
        VMSTATE_UINT8(settings, MC33972State),
        VMSTATE_UINT8(wake_sp, MC33972State),
        VMSTATE_UINT16(wake_sg, MC33972State),
        VMSTATE_UINT8(metallic_sp, MC33972State),
        VMSTATE_UINT16(metallic_sg, MC33972State),
        VMSTATE_UINT8(timer_sp, MC33972State),
        VMSTATE_UINT16(timer_sg, MC33972State),
        VMSTATE_UINT8(tri_sp, MC33972State),
        VMSTATE_UINT16(tri_sg, MC33972State),
        VMSTATE_UINT8(analog, MC33972State),
        VMSTATE_UINT8(sleep_cfg, MC33972State),
        VMSTATE_BOOL(calibrated, MC33972State),
        VMSTATE_BOOL(rst_flg, MC33972State),
        VMSTATE_UINT32(inputs, MC33972State),
        VMSTATE_UINT32(sleep_inputs, MC33972State),
        VMSTATE_BOOL(sleep, MC33972State),
        VMSTATE_BOOL(int_low, MC33972State),
        VMSTATE_BOOL(cs_low, MC33972State),
        VMSTATE_BOOL(change_in_cs, MC33972State),
        VMSTATE_BOOL(wake_in, MC33972State),
        VMSTATE_UINT32(shift, MC33972State),
        VMSTATE_UINT32(nbits, MC33972State),
        VMSTATE_TIMER_PTR(int_timer, MC33972State),
        VMSTATE_TIMER_PTR(scan_timer, MC33972State),
        VMSTATE_END_OF_LIST()
    }
};

static void mc33972_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(oc);
    MC33972Class *mc = MC33972_CLASS(oc);
    char *name;

    k->realize = mc33972_realize;
    k->transfer = mc33972_transfer;
    k->set_cs = mc33972_set_cs;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_mc33972;
    dc->desc = "NXP MC33972 multiple switch detection interface";
    device_class_set_legacy_reset(dc, mc33972_reset);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);

    mc->so_reset_flag = false;
    mc->wet_up_ua = 16000;
    mc->sus_up_ua = 2000;
    mc->wet_down_ua = 16000;
    mc->sus_down_ua = 2000;
    for (unsigned i = 0; i < MC33972_NUM_SG + MC33972_NUM_SP; i++) {
        name = i < MC33972_NUM_SG ?
               g_strdup_printf("sg%u-current-ua", i) :
               g_strdup_printf("sp%u-current-ua", i - MC33972_NUM_SG);
        object_class_property_add(oc, name, "int32", NULL,
                                  mc33972_get_current, NULL, NULL,
                                  (void *)(uintptr_t)i);
        g_free(name);
    }
}

static void mc33975_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    MC33972Class *mc = MC33972_CLASS(oc);

    dc->desc = "NXP MC33975 multiple switch detection interface";
    mc->so_reset_flag = true;
    mc->wet_up_ua = 32000;
    mc->sus_up_ua = 4000;
    mc->wet_down_ua = 16000;
    mc->sus_down_ua = 2000;
}

static const TypeInfo mc33972_types[] = {
    {
        .name = TYPE_MC33972,
        .parent = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(MC33972State),
        .class_size = sizeof(MC33972Class),
        .class_init = mc33972_class_init,
    }, {
        .name = TYPE_MC33975,
        .parent = TYPE_MC33972,
        .class_init = mc33975_class_init,
    },
};

DEFINE_TYPES(mc33972_types)
