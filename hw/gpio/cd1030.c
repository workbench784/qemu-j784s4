/*
 * NXP CD1030 33-channel multiple switch detection interface with
 * programmable wetting current
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Written from NXP's CD1030 product data sheet (Rev. 7.0, 7 October
 * 2026), sections 8.6 (INT_B), 8.8 (SPI) and 8.9 (SPI control
 * registers). The frame handling follows the MC33978 model
 * (hw/gpio/mc33978.c); the register set, the two switch status
 * registers and the reset command are the CD1030's own.
 *
 * An SPI secondary on an SSI bus: -device cd1030,bus=<spi bus>,cs=<N>.
 * Chip select is active low (CS_B).
 *
 * Inputs (GPIO in): named "sg" 0-20 are SG0-SG20, named "sp" 0-11 are
 * SP0-SP11; a high level is a closed switch, whatever the SP pin's
 * switch-to-ground or switch-to-battery setting (8.9.2).
 * Output (GPIO out): named "int-b", the INT_B pin, high when idle (the
 * pull-up), low while an interrupt is signalled.
 *
 * The frame (8.8, 8.9):
 * - 32 bits, MSB first: command byte (register address << 1 | write) and
 *   24 data bits, shifted through one 32-bit register so devices may be
 *   daisy-chained (figure 17). QEMU's SSI bus carries a byte per
 *   transfer here. When CS_B rises after a whole number of 32-bit words
 *   the last 32 bits are the command; any other count is an SPI error
 *   ("incorrect modulo", table 45) and changes nothing.
 * - MISO carries the answer to the previous command, latched on the
 *   falling edge of CS_B: its command byte, then FAULT STATUS (bit 23),
 *   INTflg (bit 22) and the register data (bits 21-0). SPI check answers
 *   0x00123456; wetting current level SP 0 and SG 0-2 answer their 24
 *   data bits: these carry no flags and clear none (8.9.1, 8.9.5-8.9.9).
 *   Wetting current level SP 1 carries the flags (table 15).
 *   The first answer after power-on, the reset command or a wake from
 *   low-power mode is the SG switch status (command byte 0x3e).
 * - Read switch status SP (0x3c): bits 11-0 SP11-SP0; SG (0x3e): bits
 *   20-0 SG20-SG0; 1 = closed; the input the AMUX selects reads 0
 *   (8.9.28, 8.9.29).
 * - Fault status (0x42): INTflg (bit 22), SPI error (10), hash fault
 *   (9), UV (7), OV (6), temperature flag (5), OT (4), INT_B wake (3),
 *   WAKE_B wake (2), SPI wake (1), POR (0). Reading it clears the flags
 *   and FAULT STATUS (8.9.30).
 * - INTflg and INT_B: set by a change of state on an input whose
 *   interrupt enable bit is set (in low-power mode: whose wake-up enable
 *   bit is set, which also returns the device to normal mode), by a
 *   change of an SP input's switch-to-battery/ground setting (8.9.2), by
 *   any fault flag, and at power-on. An answer that carries INTflg clears
 *   it and releases a latched INT_B at the falling edge of CS_B (8.6).
 *   The device configuration's INT_B out bit (14) selects latched low (0,
 *   the default) or a 100 us low pulse (1). The interrupt request
 *   command (0x47) gives a 100 us pulse and sets no INTflg (8.9.31).
 * - Enter low-power mode (0x39): the device sleeps until a wake-up; the
 *   falling edge of CS_B wakes it (SPI wake flag) and the first answer is
 *   the SG switch status with FAULT STATUS and INTflg set (8.9.27).
 * - Reset (0x49): every register back to its power-on value, as after a
 *   POR: POR flagged, FAULT STATUS and INTflg set; the answer is the SG
 *   switch status (8.9.32).
 *
 * Not modelled: analog levels (thresholds, wetting and polling currents,
 * the AMUX voltage and its hardwired SG1-SG3 selection), the polling and
 * interrupt timers of low-power mode, the WAKE_B pin, VBATP and
 * temperature (UV, OV, OT and the temperature flag stay 0), and the
 * register hash (never mismatches). NXP's errata sheet for the CD1030
 * was not read for this model.
 */

#include "qemu/osdep.h"
#include "hw/gpio/cd1030.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "trace.h"

/* register addresses (data sheet table 6) */
enum {
    REG_SPI_CHECK       = 0x00,
    REG_DEVCFG          = 0x01,
    REG_TRI_SP          = 0x02,
    REG_TRI_SG          = 0x03,
    REG_WET_SP0         = 0x04,
    REG_WET_SG0         = 0x05,
    REG_WET_SG1         = 0x06,
    REG_WET_SG2         = 0x07,
    REG_WET_SP1         = 0x08,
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
    CMD_STATUS_SP       = 0x1e,
    CMD_STATUS_SG       = 0x1f,
    CMD_FAULT_STATUS    = 0x21,
    CMD_INT_REQUEST     = 0x23,
    CMD_RESET           = 0x24,
};

#define ANSWER_FS           (1u << 23)
#define ANSWER_INTFLG       (1u << 22)
#define SPI_CHECK_ANSWER    0x00123456u
#define STATUS_CMD_BYTE     ((CMD_STATUS_SG << 1) | 0)

#define DEVCFG_INT_B_PULSE  (1u << 14)

/* fault status register (table 44) */
#define FAULT_SPI_ERROR     (1u << 10)
#define FAULT_SPI_WAKE      (1u << 1)
#define FAULT_POR           (1u << 0)

#define INT_PULSE_NS        (100 * SCALE_US)

#define SP_BITS             0xfffu
#define SG_BITS             0x1fffffu

/* write masks; 0 = not a configuration register (tables 8, 10-39) */
static const uint32_t cd1030_mask[CD1030_NUM_REGS] = {
    [REG_DEVCFG]   = 0x3ffff,
    [REG_TRI_SP]   = SP_BITS,   [REG_TRI_SG]   = SG_BITS,
    [REG_WET_SP0]  = 0xffffff,  [REG_WET_SG0]  = 0xffffff,
    [REG_WET_SG1]  = 0xffffff,  [REG_WET_SG2]  = 0x7fff,
    [REG_WET_SP1]  = 0xfff,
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

/* power-on values ("Default on POR" rows of tables 10-39) */
static const uint32_t cd1030_por[CD1030_NUM_REGS] = {
    [REG_DEVCFG]   = 0x008fff,  /* WAKE_B VDDQ check, SP0-11 to battery */
    [REG_TRI_SP]   = SP_BITS,   [REG_TRI_SG]   = SG_BITS,
    [REG_WET_SP0]  = 0xdb6db6,  /* 16 mA (110) on every input */
    [REG_WET_SG0]  = 0xdb6db6,
    [REG_WET_SG1]  = 0xdb6db6,
    [REG_WET_SG2]  = 0x006db6,
    [REG_WET_SP1]  = 0x000db6,
    [REG_IE_SP]    = SP_BITS,   [REG_IE_SG]    = SG_BITS,
    [REG_LPM_CFG]  = 0x0f,      /* interrupt timer off, 64 ms polling */
    [REG_WAKE_SP]  = SP_BITS,   [REG_WAKE_SG]  = SG_BITS,
};

static void cd1030_update_int_b(CD1030State *s)
{
    bool low = s->int_b_low || s->int_pulse;

    trace_cd1030_int_b(!low);
    qemu_set_irq(s->int_b, !low);
}

static void cd1030_pulse(CD1030State *s)
{
    s->int_pulse = true;
    timer_mod(s->pulse_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + INT_PULSE_NS);
    cd1030_update_int_b(s);
}

static void cd1030_pulse_end(void *opaque)
{
    CD1030State *s = opaque;

    s->int_pulse = false;
    cd1030_update_int_b(s);
}

/* an interrupt event: INTflg and INT_B as the device configuration says */
static void cd1030_interrupt(CD1030State *s)
{
    s->intflg = true;
    if (s->regs[REG_DEVCFG] & DEVCFG_INT_B_PULSE) {
        cd1030_pulse(s);
    } else {
        s->int_b_low = true;
        cd1030_update_int_b(s);
    }
}

static void cd1030_fault(CD1030State *s, uint32_t flag)
{
    s->faults |= flag;
    s->fault_status = true;
    cd1030_interrupt(s);
}

static void cd1030_wake(CD1030State *s)
{
    s->lpm = false;
    s->fault_status = true;
    s->last_cmd = STATUS_CMD_BYTE;
    trace_cd1030_lpm(false);
}

/* power-on values, POR flagged, INT_B latched low (7.1.6, 8.6, 8.9.32) */
static void cd1030_por_state(CD1030State *s)
{
    memcpy(s->regs, cd1030_por, sizeof(s->regs));
    timer_del(s->pulse_timer);
    s->int_pulse = false;
    s->faults |= FAULT_POR;
    s->fault_status = true;
    s->intflg = true;
    s->int_b_low = true;
    s->lpm = false;
    s->last_cmd = STATUS_CMD_BYTE;
    cd1030_update_int_b(s);
}

/* asel 1-21: SG0-SG20, 22-33: SP0-SP11 (table 41) */
static uint32_t cd1030_status_sg(CD1030State *s)
{
    unsigned asel = s->regs[REG_AMUX] & 0x3f;
    uint32_t st = s->sg;

    if (asel >= 1 && asel <= CD1030_NUM_SG) {
        st &= ~(1u << (asel - 1));
    }
    return st;
}

static uint32_t cd1030_status_sp(CD1030State *s)
{
    unsigned asel = s->regs[REG_AMUX] & 0x3f;
    uint32_t st = s->sp;

    if (asel > CD1030_NUM_SG && asel <= CD1030_NUM_SG + CD1030_NUM_SP) {
        st &= ~(1u << (asel - 1 - CD1030_NUM_SG));
    }
    return st;
}

/* the answer to the last command, latched at the falling edge of CS_B */
static uint32_t cd1030_answer(CD1030State *s)
{
    uint8_t cmd = s->last_cmd;
    unsigned addr = cmd >> 1;
    uint32_t flags = (s->fault_status ? ANSWER_FS : 0) |
                     (s->intflg ? ANSWER_INTFLG : 0);
    uint32_t data;

    switch (addr) {
    case REG_SPI_CHECK:
        return SPI_CHECK_ANSWER;
    case REG_WET_SP0:
    case REG_WET_SG0:
    case REG_WET_SG1:
    case REG_WET_SG2:
        /*
         * HW-VERIFY(cd1030): wetting current level SG register 2 answers
         * its data with no flags, like SP 0 and SG 0-1, though its bits
         * 23-15 are unused; TI: NXP table 18 gives "bits [23 - 0]
         * Register Data" as its MISO word, table 15 gives SP register 1
         * the flags; check: on a board with the POR flag still set, read
         * register 0x07 and see whether bits 23-22 are set.
         */
        return ((uint32_t)cmd << 24) | s->regs[addr];
    case CMD_STATUS_SP:
        data = cd1030_status_sp(s);
        break;
    case CMD_STATUS_SG:
        data = cd1030_status_sg(s);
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
        data = addr < CD1030_NUM_REGS ? s->regs[addr] : 0;
        break;
    }
    /*
     * HW-VERIFY(cd1030): INTflg and a latched INT_B clear at the falling
     * edge of CS_B; TI: NXP 8.6 says 1.0 us after it (8.9 says 1.0 ms
     * for the fault status read); check: scope INT_B against CS_B with a
     * switch change pending.
     */
    s->intflg = false;
    s->int_b_low = false;
    cd1030_update_int_b(s);
    return ((uint32_t)cmd << 24) | flags | (data & 0x3fffff);
}

static void cd1030_command(CD1030State *s, uint32_t word)
{
    uint8_t cmd = word >> 24;
    unsigned addr = cmd >> 1;
    bool wr = cmd & 1;
    uint32_t data = word & 0xffffff;
    uint32_t old;

    trace_cd1030_command(word);
    switch (addr) {
    case CMD_ENTER_LPM:
        if (!wr) {
            break;
        }
        s->lpm = true;
        s->last_cmd = STATUS_CMD_BYTE;
        trace_cd1030_lpm(true);
        return;
    case CMD_INT_REQUEST:
        if (!wr) {
            break;
        }
        s->last_cmd = cmd;
        cd1030_pulse(s);
        return;
    case CMD_RESET:
        if (!wr) {
            break;
        }
        /*
         * HW-VERIFY(cd1030): the reset command sets the POR fault flag
         * and latches INT_B low as a power-on does; TI: NXP 8.9.32 says
         * the device "behaves in the same way as if a POR has occurred"
         * with FAULT STATUS and INTflg set; check: send 0x4900_0000, then
         * read the fault status and watch INT_B.
         */
        cd1030_por_state(s);
        return;
    case REG_SPI_CHECK:
    case CMD_STATUS_SP:
    case CMD_STATUS_SG:
    case CMD_FAULT_STATUS:
        if (wr) {
            break;
        }
        s->last_cmd = cmd;
        return;
    default:
        if (addr >= CD1030_NUM_REGS || !cd1030_mask[addr]) {
            break;
        }
        if (wr) {
            old = s->regs[addr];
            s->regs[addr] = data & cd1030_mask[addr];
            /*
             * HW-VERIFY(cd1030): a change of an SP input's switch-to-
             * battery/ground setting interrupts whatever its interrupt
             * enable bit; TI: NXP 8.9.2 says "the chip generates an
             * interrupt" and names no enable; check: with interrupt
             * enable SP 0, flip device configuration bit 0 and watch
             * INT_B.
             */
            if (addr == REG_DEVCFG &&
                ((old ^ s->regs[addr]) & SP_BITS)) {
                cd1030_interrupt(s);
            }
        }
        s->last_cmd = cmd;
        return;
    }
    /*
     * HW-VERIFY(cd1030): a command with an address the data sheet does
     * not list, or with the wrong read/write bit, changes nothing, sets
     * the SPI error flag and is answered by its own command byte with
     * the flags and no data; TI: NXP table 45 names a wrong address as
     * an SPI error and is silent on the answer; check: send 0x1200_0000
     * and read the next answer and the fault status.
     */
    qemu_log_mask(LOG_GUEST_ERROR, "cd1030: bad command 0x%08x\n", word);
    s->last_cmd = cmd;
    cd1030_fault(s, FAULT_SPI_ERROR);
}

static int cd1030_set_cs(SSIPeripheral *dev, bool level)
{
    CD1030State *s = CD1030(dev);

    if (!level) {
        /* CS_B falls: a wake-up in low-power mode, then the answer */
        if (s->lpm) {
            s->faults |= FAULT_SPI_WAKE;
            cd1030_wake(s);
            s->intflg = true;
        }
        s->shift = cd1030_answer(s);
        s->nbits = 0;
        trace_cd1030_answer(s->shift);
        return 0;
    }
    /* CS_B rises; toggled with no clock it is ignored */
    if (s->nbits == 0) {
        return 0;
    }
    if (s->nbits % 32) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "cd1030: frame of %u bits dropped\n", s->nbits);
        cd1030_fault(s, FAULT_SPI_ERROR);
    } else {
        cd1030_command(s, s->shift);
    }
    s->nbits = 0;
    return 0;
}

static uint32_t cd1030_transfer(SSIPeripheral *dev, uint32_t val)
{
    CD1030State *s = CD1030(dev);
    uint32_t out = s->shift >> 24;

    s->shift = (s->shift << 8) | (val & 0xff);
    s->nbits += 8;
    return out;
}

static void cd1030_set_input(CD1030State *s, uint32_t *inputs, int bit,
                             int level, int ie_reg, int wake_reg)
{
    uint32_t old = *inputs;

    *inputs = deposit32(*inputs, bit, 1, level != 0);
    if (*inputs == old) {
        return;
    }
    trace_cd1030_inputs(s->sg, s->sp);
    if (s->lpm) {
        if (s->regs[wake_reg] & (1u << bit)) {
            cd1030_wake(s);
            cd1030_interrupt(s);
        }
        return;
    }
    if (s->regs[ie_reg] & (1u << bit)) {
        cd1030_interrupt(s);
    }
}

static void cd1030_set_sg(void *opaque, int n, int level)
{
    CD1030State *s = opaque;

    cd1030_set_input(s, &s->sg, n, level, REG_IE_SG, REG_WAKE_SG);
}

static void cd1030_set_sp(void *opaque, int n, int level)
{
    CD1030State *s = opaque;

    cd1030_set_input(s, &s->sp, n, level, REG_IE_SP, REG_WAKE_SP);
}

/* power-on: registers at their defaults, POR flagged, INT_B low */
static void cd1030_reset(DeviceState *dev)
{
    CD1030State *s = CD1030(dev);

    s->faults = 0;
    s->shift = 0;
    s->nbits = 0;
    cd1030_por_state(s);
}

static void cd1030_realize(SSIPeripheral *dev, Error **errp)
{
    CD1030State *s = CD1030(dev);

    qdev_init_gpio_in_named(DEVICE(dev), cd1030_set_sg, "sg",
                            CD1030_NUM_SG);
    qdev_init_gpio_in_named(DEVICE(dev), cd1030_set_sp, "sp",
                            CD1030_NUM_SP);
    qdev_init_gpio_out_named(DEVICE(dev), &s->int_b, "int-b", 1);
    s->pulse_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cd1030_pulse_end, s);
}

static const VMStateDescription vmstate_cd1030 = {
    .name = TYPE_CD1030,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_SSI_PERIPHERAL(parent_obj, CD1030State),
        VMSTATE_UINT32_ARRAY(regs, CD1030State, CD1030_NUM_REGS),
        VMSTATE_UINT32(sg, CD1030State),
        VMSTATE_UINT32(sp, CD1030State),
        VMSTATE_UINT32(faults, CD1030State),
        VMSTATE_BOOL(fault_status, CD1030State),
        VMSTATE_BOOL(intflg, CD1030State),
        VMSTATE_BOOL(int_b_low, CD1030State),
        VMSTATE_BOOL(int_pulse, CD1030State),
        VMSTATE_BOOL(lpm, CD1030State),
        VMSTATE_UINT32(shift, CD1030State),
        VMSTATE_UINT32(nbits, CD1030State),
        VMSTATE_UINT8(last_cmd, CD1030State),
        VMSTATE_TIMER_PTR(pulse_timer, CD1030State),
        VMSTATE_END_OF_LIST()
    }
};

static void cd1030_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(oc);

    k->realize = cd1030_realize;
    k->transfer = cd1030_transfer;
    k->set_cs = cd1030_set_cs;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_cd1030;
    dc->desc = "NXP CD1030 multiple switch detection interface";
    device_class_set_legacy_reset(dc, cd1030_reset);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo cd1030_types[] = {
    {
        .name = TYPE_CD1030,
        .parent = TYPE_SSI_PERIPHERAL,
        .instance_size = sizeof(CD1030State),
        .class_init = cd1030_class_init,
    },
};

DEFINE_TYPES(cd1030_types)
