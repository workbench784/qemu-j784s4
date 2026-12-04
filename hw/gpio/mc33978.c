/*
 * NXP MC33978 22-channel multiple switch detection interface with
 * programmable wetting current
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Written from NXP's MC33978 product data sheet (Rev. 10, 20 August 2024),
 * sections 9.7 (INT_B), 9.9 (SPI) and 9.10 (SPI control registers).
 *
 * An SPI secondary on an SSI bus: -device mc33978,bus=<spi bus>,cs=<N>.
 * Type mc34978 is the MC34978: the data sheet covers both (MC33978 and
 * MC34978 part numbers in one document), the two differing only in their
 * ambient temperature range, which is not modelled; it behaves as the
 * mc33978 in every register and answer.
 * Chip select is active low (CS_B).
 *
 * Inputs (GPIO in): named "sg" 0-13 are SG0-SG13, named "sp" 0-7 are
 * SP0-SP7; a high level is a closed switch, whatever the SP pin's
 * switch-to-ground or switch-to-battery setting (9.10.2: "regardless of
 * the setting, when the SPn input switch is closed a logic [1] is placed
 * in the serial output response register").
 * Output (GPIO out): named "int-b", the INT_B pin, high when idle (the
 * pull-up), low while an interrupt is signalled.
 *
 * The frame (9.9, 9.10):
 * - 32 bits, MSB first: command byte (register address << 1 | write) and
 *   24 data bits. Bits shift through one 32-bit register, MOSI in and
 *   MISO out, so several devices may be daisy-chained (figure 22).
 *   QEMU's SSI bus carries a byte per transfer here (the McSPI sends a
 *   word as bytes, MSB first). When CS_B rises after a whole number of
 *   32-bit words the last 32 bits are the command; any other count is an
 *   illegal frame: it changes nothing and sets the SPI error flag. CS_B
 *   toggled with no clock is ignored ("modulo 0 is ignored").
 * - MISO carries the answer to the previous command, latched on the
 *   falling edge of CS_B: its command byte, then FAULT STATUS (bit 23),
 *   INTflg (bit 22) and the register data (bits 21-0). SPI check answers
 *   0x00123456 and the three wetting current level registers answer their
 *   24 data bits: these carry no flags and clear none (9.10.1, 9.10.27).
 *   The first answer after power-on, the reset command or a wake from
 *   low-power mode is the switch status (command byte 0x3e).
 * - Read switch status (0x3e): bits 21-14 SP7-SP0, 13-0 SG13-SG0, 1 =
 *   closed; the input the AMUX selects reads 0 (9.10.26).
 * - Fault status (0x42): INTflg (bit 22), SPI error (10), hash fault
 *   (9), UV (7), OV (6), temperature warning (5), OT (4), INT_B wake (3),
 *   WAKE_B wake (2), SPI wake (1), POR (0). Reading it clears the flags
 *   and FAULT STATUS (9.10.27, 9.10.28).
 * - INTflg and INT_B: set by a change of state on an input whose
 *   interrupt enable bit is set (in low-power mode: whose wake-up enable
 *   bit is set, which also returns the device to normal mode), by any
 *   fault flag, and at power-on. An answer that carries INTflg clears it
 *   and releases a latched INT_B at the falling edge of CS_B (9.7). The
 *   device configuration's INT_B out bit selects latched low (0, the
 *   default) or a 100 us low pulse (1). The interrupt request command
 *   (0x47) gives a 100 us pulse and does not set INTflg (9.10.29).
 * - Enter low-power mode (0x39): the device sleeps until a wake-up; the
 *   falling edge of CS_B wakes it (SPI wake flag) and the first answer is
 *   the switch status with FAULT STATUS and INTflg set (9.10.25).
 * - Reset (0x49): every configuration register back to its power-on
 *   value; the answer is the switch status (9.10.30).
 *
 * The variant mc33cd1020 is NXP's CD1020 (product data sheet Rev. 5,
 * 20 August 2024): the same SPI addresses and answers (its table 4 is
 * the MC33978's table 12), less these fields, which it lists as unused
 * or leaves out:
 * - device configuration bits 9-8, Aconfig1-0 (CD1020 table 7: unused);
 * - low-power mode configuration bits 7-4, the interrupt timer int3-0
 *   (CD1020 table 19: unused, only poll3-0);
 * - the slow polling SP/SG and wake-up debounce SP/SG registers,
 *   addresses 0x18-0x1b (absent from CD1020 table 4): a command to them
 *   is a wrong address, an SPI error (CD1020 table 35).
 * Unused bits read 0 and ignore writes, as in the MC33978.
 *
 * Not modelled: analog levels (thresholds, wetting and sustain currents,
 * the AMUX voltage), the polling and interrupt timers of low-power mode,
 * the WAKE_B pin, VBATP and temperature (UV, OV, OT and the temperature
 * warning stay 0), and the register hash (never mismatches).
 */

#include "qemu/osdep.h"
#include "hw/gpio/mc33978.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "trace.h"

/* register addresses (data sheet table 11) */
enum {
    REG_SPI_CHECK       = 0x00,
    REG_DEVCFG          = 0x01,
    REG_TRI_SP          = 0x02,
    REG_TRI_SG          = 0x03,
    REG_WET_SP          = 0x04,
    REG_WET_SG0         = 0x05,
    REG_WET_SG1         = 0x06,
    REG_CWET_SP         = 0x0b,
    REG_CWET_SG         = 0x0c,
    REG_IE_SP           = 0x0d,
    REG_IE_SG           = 0x0e,
    REG_LPM_CFG         = 0x0f,
    REG_WAKE_SP         = 0x10,
    REG_WAKE_SG         = 0x11,
    REG_CMP_SP          = 0x12,
    REG_CMP_SG          = 0x13,
    REG_LPMTH_SP        = 0x14,
    REG_LPMTH_SG        = 0x15,
    REG_POLL_SP         = 0x16,
    REG_POLL_SG         = 0x17,
    REG_SLOW_SP         = 0x18,
    REG_SLOW_SG         = 0x19,
    REG_DEB_SP          = 0x1a,
    REG_DEB_SG          = 0x1b,
    CMD_ENTER_LPM       = 0x1c,
    REG_AMUX            = 0x1d,
    CMD_SWITCH_STATUS   = 0x1f,
    CMD_FAULT_STATUS    = 0x21,
    CMD_INT_REQUEST     = 0x23,
    CMD_RESET           = 0x24,
};

#define ANSWER_FS           (1u << 23)
#define ANSWER_INTFLG       (1u << 22)
#define SPI_CHECK_ANSWER    0x00123456u
#define STATUS_CMD_BYTE     ((CMD_SWITCH_STATUS << 1) | 0)

#define DEVCFG_INT_B_PULSE  (1u << 10)

/* fault status register (table 46) */
#define FAULT_SPI_ERROR     (1u << 10)
#define FAULT_SPI_WAKE      (1u << 1)
#define FAULT_POR           (1u << 0)

#define INT_PULSE_NS        (100 * SCALE_US)

#define SP_BITS             0xffu
#define SG_BITS             0x3fffu

/* write masks; 0 = not a configuration register */
static const uint32_t mc33978_mask[MC33978_NUM_REGS] = {
    [REG_DEVCFG]   = 0x3fff,
    [REG_TRI_SP]   = SP_BITS,   [REG_TRI_SG]   = SG_BITS,
    [REG_WET_SP]   = 0xffffff,  [REG_WET_SG0]  = 0xffffff,
    [REG_WET_SG1]  = 0x3ffff,
    [REG_CWET_SP]  = SP_BITS,   [REG_CWET_SG]  = SG_BITS,
    [REG_IE_SP]    = SP_BITS,   [REG_IE_SG]    = SG_BITS,
    [REG_LPM_CFG]  = 0xff,
    [REG_WAKE_SP]  = SP_BITS,   [REG_WAKE_SG]  = SG_BITS,
    [REG_CMP_SP]   = SP_BITS,   [REG_CMP_SG]   = SG_BITS,
    [REG_LPMTH_SP] = SP_BITS,   [REG_LPMTH_SG] = SG_BITS,
    [REG_POLL_SP]  = SP_BITS,   [REG_POLL_SG]  = SG_BITS,
    [REG_SLOW_SP]  = SP_BITS,   [REG_SLOW_SG]  = SG_BITS,
    [REG_DEB_SP]   = SP_BITS,   [REG_DEB_SG]   = SG_BITS,
    [REG_AMUX]     = 0x7f,
};

/* the CD1020: no Aconfig, no interrupt timer, no 0x18-0x1b */
static const uint32_t cd1020_mask[MC33978_NUM_REGS] = {
    [REG_DEVCFG]   = 0x3cff,
    [REG_TRI_SP]   = SP_BITS,   [REG_TRI_SG]   = SG_BITS,
    [REG_WET_SP]   = 0xffffff,  [REG_WET_SG0]  = 0xffffff,
    [REG_WET_SG1]  = 0x3ffff,
    [REG_CWET_SP]  = SP_BITS,   [REG_CWET_SG]  = SG_BITS,
    [REG_IE_SP]    = SP_BITS,   [REG_IE_SG]    = SG_BITS,
    [REG_LPM_CFG]  = 0x0f,
    [REG_WAKE_SP]  = SP_BITS,   [REG_WAKE_SG]  = SG_BITS,
    [REG_CMP_SP]   = SP_BITS,   [REG_CMP_SG]   = SG_BITS,
    [REG_LPMTH_SP] = SP_BITS,   [REG_LPMTH_SG] = SG_BITS,
    [REG_POLL_SP]  = SP_BITS,   [REG_POLL_SG]  = SG_BITS,
    [REG_AMUX]     = 0x7f,
};

/* power-on values ("Default on POR" rows of tables 14-43) */
static const uint32_t mc33978_por[MC33978_NUM_REGS] = {
    [REG_DEVCFG]   = 0x0008ff,  /* WAKE_B VDDQ check, SP0-7 to battery */
    [REG_TRI_SP]   = SP_BITS,   [REG_TRI_SG]   = SG_BITS,
    [REG_WET_SP]   = 0xdb6db6,  /* 16 mA on every input */
    [REG_WET_SG0]  = 0xdb6db6,
    [REG_WET_SG1]  = 0x036db6,
    [REG_IE_SP]    = SP_BITS,   [REG_IE_SG]    = SG_BITS,
    [REG_LPM_CFG]  = 0x0f,      /* interrupt timer off, 64 ms polling */
    [REG_WAKE_SP]  = SP_BITS,   [REG_WAKE_SG]  = SG_BITS,
};

/* every configuration register to its power-on value, the variant's bits */
static void mc33978_load_por(MC33978State *s)
{
    for (int i = 0; i < MC33978_NUM_REGS; i++) {
        s->regs[i] = mc33978_por[i] & s->wmask[i];
    }
}

static uint32_t mc33978_pair(MC33978State *s, int sp_reg, int sg_reg)
{
    return (s->regs[sg_reg] & SG_BITS) |
           ((s->regs[sp_reg] & SP_BITS) << MC33978_NUM_SG);
}

static void mc33978_update_int_b(MC33978State *s)
{
    bool low = s->int_b_low || s->int_pulse;

    trace_mc33978_int_b(!low);
    qemu_set_irq(s->int_b, !low);
}

static void mc33978_pulse(MC33978State *s)
{
    s->int_pulse = true;
    timer_mod(s->pulse_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + INT_PULSE_NS);
    mc33978_update_int_b(s);
}

static void mc33978_pulse_end(void *opaque)
{
    MC33978State *s = opaque;

    s->int_pulse = false;
    mc33978_update_int_b(s);
}

/* an interrupt event: INTflg and INT_B as the device configuration says */
static void mc33978_interrupt(MC33978State *s)
{
    s->intflg = true;
    if (s->regs[REG_DEVCFG] & DEVCFG_INT_B_PULSE) {
        mc33978_pulse(s);
    } else {
        s->int_b_low = true;
        mc33978_update_int_b(s);
    }
}

static void mc33978_fault(MC33978State *s, uint32_t flag)
{
    s->faults |= flag;
    s->fault_status = true;
    mc33978_interrupt(s);
}

static void mc33978_wake(MC33978State *s)
{
    s->lpm = false;
    s->fault_status = true;
    s->last_cmd = STATUS_CMD_BYTE;
    trace_mc33978_lpm(false);
}

static uint32_t mc33978_status(MC33978State *s)
{
    uint32_t st = s->inputs;
    unsigned asel = s->regs[REG_AMUX] & 0x3f;

    if (asel >= 1 && asel <= MC33978_NUM_SG + MC33978_NUM_SP) {
        st &= ~(1u << (asel - 1));
    }
    return st;
}

/* the answer to the last command, latched at the falling edge of CS_B */
static uint32_t mc33978_answer(MC33978State *s)
{
    uint8_t cmd = s->last_cmd;
    unsigned addr = cmd >> 1;
    uint32_t flags = (s->fault_status ? ANSWER_FS : 0) |
                     (s->intflg ? ANSWER_INTFLG : 0);
    uint32_t data;

    switch (addr) {
    case REG_SPI_CHECK:
        return SPI_CHECK_ANSWER;
    case REG_WET_SP:
    case REG_WET_SG0:
    case REG_WET_SG1:
        /*
         * HW-VERIFY(mc33978): the wetting current level answers carry 24
         * data bits and no flags, SG register 1 too; TI: NXP 9.10.27
         * exempts the wetting current registers from the flags, but
         * table 12 draws FS and INT above SG register 1's 18 bits; check:
         * on a board with a fault pending, read register 0x06 and see
         * whether bits 23-22 are set.
         */
        return ((uint32_t)cmd << 24) | s->regs[addr];
    case CMD_SWITCH_STATUS:
        data = mc33978_status(s);
        break;
    case CMD_FAULT_STATUS:
        data = s->faults;
        flags &= ANSWER_INTFLG;         /* bit 23 is unused here */
        s->faults = 0;
        s->fault_status = false;
        break;
    case CMD_INT_REQUEST:
        data = 0;
        break;
    default:
        data = addr < MC33978_NUM_REGS ? s->regs[addr] : 0;
        break;
    }
    /*
     * HW-VERIFY(mc33978): INTflg and a latched INT_B clear at the falling
     * edge of CS_B; TI: NXP 9.7 says 1.0 us after it; check: scope INT_B
     * against CS_B with a switch change pending.
     */
    s->intflg = false;
    s->int_b_low = false;
    mc33978_update_int_b(s);
    return ((uint32_t)cmd << 24) | flags | (data & 0x3fffff);
}

static void mc33978_command(MC33978State *s, uint32_t word)
{
    uint8_t cmd = word >> 24;
    unsigned addr = cmd >> 1;
    bool wr = cmd & 1;
    uint32_t data = word & 0xffffff;

    trace_mc33978_command(word);
    switch (addr) {
    case CMD_ENTER_LPM:
        if (!wr) {
            break;
        }
        s->lpm = true;
        s->last_cmd = STATUS_CMD_BYTE;
        trace_mc33978_lpm(true);
        return;
    case CMD_INT_REQUEST:
        if (!wr) {
            break;
        }
        s->last_cmd = cmd;
        mc33978_pulse(s);
        return;
    case CMD_RESET:
        if (!wr) {
            break;
        }
        mc33978_load_por(s);
        s->last_cmd = STATUS_CMD_BYTE;
        return;
    case REG_SPI_CHECK:
    case CMD_SWITCH_STATUS:
    case CMD_FAULT_STATUS:
        if (wr) {
            break;
        }
        s->last_cmd = cmd;
        return;
    default:
        if (addr >= MC33978_NUM_REGS || !s->wmask[addr]) {
            break;
        }
        if (wr) {
            s->regs[addr] = data & s->wmask[addr];
        }
        s->last_cmd = cmd;
        return;
    }
    /*
     * HW-VERIFY(mc33978): a command with an address the data sheet does
     * not list, or with the wrong read/write bit, changes nothing, sets
     * the SPI error flag and is answered by its own command byte with
     * the flags and no data; TI: NXP table 46 names a wrong address as
     * an SPI error and is silent on the answer; check: send 0x1000_0000
     * and read the next answer and the fault status.
     */
    qemu_log_mask(LOG_GUEST_ERROR, "mc33978: bad command 0x%08x\n", word);
    s->last_cmd = cmd;
    mc33978_fault(s, FAULT_SPI_ERROR);
}

static int mc33978_set_cs(SSIPeripheral *dev, bool level)
{
    MC33978State *s = MC33978(dev);

    if (!level) {
        /* CS_B falls: a wake-up in low-power mode, then the answer */
        if (s->lpm) {
            s->faults |= FAULT_SPI_WAKE;
            mc33978_wake(s);
            s->intflg = true;
        }
        s->shift = mc33978_answer(s);
        s->nbits = 0;
        trace_mc33978_answer(s->shift);
        return 0;
    }
    /* CS_B rises */
    if (s->nbits == 0) {
        return 0;
    }
    if (s->nbits % 32) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mc33978: frame of %u bits dropped\n", s->nbits);
        mc33978_fault(s, FAULT_SPI_ERROR);
    } else {
        mc33978_command(s, s->shift);
    }
    s->nbits = 0;
    return 0;
}

static uint32_t mc33978_transfer(SSIPeripheral *dev, uint32_t val)
{
    MC33978State *s = MC33978(dev);
    uint32_t out = s->shift >> 24;

    s->shift = (s->shift << 8) | (val & 0xff);
    s->nbits += 8;
    return out;
}

static void mc33978_set_input(MC33978State *s, int bit, int level)
{
    uint32_t old = s->inputs;
    uint32_t enabled;

    s->inputs = deposit32(s->inputs, bit, 1, level != 0);
    if (s->inputs == old) {
        return;
    }
    trace_mc33978_inputs(s->inputs);
    if (s->lpm) {
        enabled = mc33978_pair(s, REG_WAKE_SP, REG_WAKE_SG);
        if (enabled & (1u << bit)) {
            mc33978_wake(s);
            mc33978_interrupt(s);
        }
        return;
    }
    enabled = mc33978_pair(s, REG_IE_SP, REG_IE_SG);
    if (enabled & (1u << bit)) {
        mc33978_interrupt(s);
    }
}

static void mc33978_set_sg(void *opaque, int n, int level)
{
    mc33978_set_input(opaque, n, level);
}

static void mc33978_set_sp(void *opaque, int n, int level)
{
    mc33978_set_input(opaque, MC33978_NUM_SG + n, level);
}

/* power-on: registers at their defaults, POR flagged, INT_B low */
static void mc33978_reset(DeviceState *dev)
{
    MC33978State *s = MC33978(dev);

    mc33978_load_por(s);
    timer_del(s->pulse_timer);
    s->int_pulse = false;
    s->faults = FAULT_POR;
    s->fault_status = true;
    s->intflg = true;
    s->int_b_low = true;
    s->lpm = false;
    s->shift = 0;
    s->nbits = 0;
    s->last_cmd = STATUS_CMD_BYTE;
    mc33978_update_int_b(s);
}

static void mc33978_realize(SSIPeripheral *dev, Error **errp)
{
    MC33978State *s = MC33978(dev);

    qdev_init_gpio_in_named(DEVICE(dev), mc33978_set_sg, "sg",
                            MC33978_NUM_SG);
    qdev_init_gpio_in_named(DEVICE(dev), mc33978_set_sp, "sp",
                            MC33978_NUM_SP);
    qdev_init_gpio_out_named(DEVICE(dev), &s->int_b, "int-b", 1);
    s->pulse_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mc33978_pulse_end, s);
}

static void mc33978_init(Object *obj)
{
    MC33978(obj)->wmask = mc33978_mask;
}

static void cd1020_init(Object *obj)
{
    MC33978(obj)->wmask = cd1020_mask;
}

static const VMStateDescription vmstate_mc33978 = {
    .name = TYPE_MC33978,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, MC33978State),
        VMSTATE_UINT32_ARRAY(regs, MC33978State, MC33978_NUM_REGS),
        VMSTATE_UINT32(inputs, MC33978State),
        VMSTATE_UINT32(faults, MC33978State),
        VMSTATE_BOOL(fault_status, MC33978State),
        VMSTATE_BOOL(intflg, MC33978State),
        VMSTATE_BOOL(int_b_low, MC33978State),
        VMSTATE_BOOL(int_pulse, MC33978State),
        VMSTATE_BOOL(lpm, MC33978State),
        VMSTATE_UINT32(shift, MC33978State),
        VMSTATE_UINT32(nbits, MC33978State),
        VMSTATE_UINT8(last_cmd, MC33978State),
        VMSTATE_TIMER_PTR(pulse_timer, MC33978State),
        VMSTATE_END_OF_LIST()
    }
};

static void mc33978_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(oc);

    k->realize = mc33978_realize;
    k->transfer = mc33978_transfer;
    k->set_cs = mc33978_set_cs;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_mc33978;
    dc->desc = "NXP MC33978 multiple switch detection interface";
    device_class_set_legacy_reset(dc, mc33978_reset);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static void mc34978_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->desc = "NXP MC34978 multiple switch detection interface";
}

static void cd1020_class_init(ObjectClass *oc, const void *data)
{
    DEVICE_CLASS(oc)->desc = "NXP CD1020 multiple switch detection interface";
}

static const TypeInfo mc33978_types[] = {
    {
        .name = TYPE_MC33978,
        .parent = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(MC33978State),
        .instance_init = mc33978_init,
        .class_init = mc33978_class_init,
    }, {
        .name = TYPE_MC33CD1020,
        .parent = TYPE_MC33978,
        .instance_init = cd1020_init,
        .class_init = cd1020_class_init,
    },
    {
        .name = TYPE_MC34978,
        .parent = TYPE_MC33978,
        .class_init = mc34978_class_init,
    },
};

DEFINE_TYPES(mc33978_types)
