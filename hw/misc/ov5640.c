/*
 * OmniVision OV5640 camera sensor: SCCB (I2C) register stub
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What it is for
 * --------------
 * TI's EVM overlay k3-j784s4-evm-csi2-ov5640.dtso (TI Linux 11.02.18)
 * puts an OV5640 ("ovti,ov5640") on main_i2c5 at 0x3c, its CSI-2 port
 * on CSI_RX_IF2.  Linux's ov5640 driver (drivers/media/i2c/ov5640.c)
 * must read the chip ID before it registers the subdevice, and only then
 * does j721e-csi2rx's async notifier complete and /dev/videoN appear.
 * Attach it with -device ov5640,bus=i2c-bus.5,address=0x3c.
 *
 * What is modelled
 * ----------------
 *  - The SCCB protocol as the driver uses it (ov5640_write_reg / ov5640_read_reg, ov5640.c:1179-1235): a
 *    write is a 16-bit big-endian register address and data bytes; a
 *    read is the address written, then a repeated start and data bytes.
 *    The address auto-increments per data byte (ov5640_read_reg16 reads
 *    two bytes in one transfer, ov5640.c:1236).
 *  - CHIP_ID 0x300a/0x300b read 0x56/0x40, read-only: the value the
 *    driver checks for (0x5640, ov5640_check_chip_id, ov5640.c:3866-3885).  OmniVision's data sheet
 *    is not among the downloads: no other reset value is known, so every
 *    other register reads 0 until written, then what was written.  The
 *    driver's reads (PLL, timing, AEC registers) come after its init
 *    table wrote them, and it guards its divisions (ov5640_get_sysclk, ov5640.c:1900).
 *  - SYSTEM_CTRL0 0x3008 bit 7 (software reset: the driver writes
 *    OV5640_REG_SYS_CTRL0_SW_RST 0x82, ov5640.c:54, 2469): taken as
 *    self-clearing, the other registers
 *    keep their values (the model's reading).
 *  - Streaming: IO_MIPI_CTRL00 0x300e and FRAME_CTRL01 0x4202 as the
 *    driver's ov5640_set_stream_mipi() writes them (0x45/0x00 on,
 *    0x40/0x0f off, ov5640.c:1829-1857): "streaming" is 0x300e bit 2
 *    (MIPI enable) set and 0x4202 = 0; logged under -d unimp at each
 *    change.  No pixel data: the CSI-2 link is not modelled.
 * Not modelled: the image pipeline, autofocus firmware, PLL timing, the
 * power-down and reset pins (the driver drives them through exp5).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/i2c/i2c.h"
#include "migration/vmstate.h"
#include "qom/object.h"

#define TYPE_OV5640 "ov5640"
OBJECT_DECLARE_SIMPLE_TYPE(OV5640State, OV5640)

#define OV5640_CHIP_ID_HI       0x300a
#define OV5640_CHIP_ID_LO       0x300b
#define OV5640_SYS_CTRL0        0x3008
#define OV5640_SYS_CTRL0_SRST   0x80
#define OV5640_IO_MIPI_CTRL00   0x300e
#define OV5640_FRAME_CTRL01     0x4202

struct OV5640State {
    I2CSlave parent_obj;

    uint8_t regs[0x10000];
    uint16_t addr;
    uint8_t nbytes;     /* bytes received in this write transfer */
    bool streaming;
};

static uint8_t ov5640_get(OV5640State *s, uint16_t a)
{
    switch (a) {
    case OV5640_CHIP_ID_HI:
        return 0x56;
    case OV5640_CHIP_ID_LO:
        return 0x40;
    default:
        return s->regs[a];
    }
}

static void ov5640_update_stream(OV5640State *s)
{
    bool on = (s->regs[OV5640_IO_MIPI_CTRL00] & 0x04) &&
              s->regs[OV5640_FRAME_CTRL01] == 0;

    if (on != s->streaming) {
        s->streaming = on;
        qemu_log_mask(LOG_UNIMP, "ov5640: stream %s (0x300e=0x%02x, "
                      "0x4202=0x%02x): no pixel data, no CSI-2 link "
                      "modelled\n", on ? "on" : "off",
                      s->regs[OV5640_IO_MIPI_CTRL00],
                      s->regs[OV5640_FRAME_CTRL01]);
    }
}

static void ov5640_put(OV5640State *s, uint16_t a, uint8_t v)
{
    if (a == OV5640_CHIP_ID_HI || a == OV5640_CHIP_ID_LO) {
        qemu_log_mask(LOG_GUEST_ERROR, "ov5640: write 0x%02x to read-only "
                      "CHIP_ID 0x%04x\n", v, a);
        return;
    }
    if (a == OV5640_SYS_CTRL0) {
        /* HW-VERIFY(csi): the OV5640 sensor's software reset (SYSTEM_CTRL0 0x3008 bit 7) clears itself and leaves every other register as it was, and every register but CHIP_ID (0x300A/0x300B = 56h/40h) reads 0 until it is written; TI: silent (not a TI part; OmniVision's OV5640 data sheet is not among the project's documents, the values are what Linux's ov5640.c writes and checks); check: on the EVM with the OV5640 module of TI's overlay k3-j784s4-evm-csi2-ov5640.dtso powered (I2C bus 5, address 0x3C, driver unbound or i2ctransfer -f): write a non-default value to 0x3103, then `i2ctransfer -f -y 5 w3@0x3c 0x30 0x08 0x82` and read 0x3008 and 0x3103 back (`w2@0x3c 0x30 0x08 r1`): 02h and the written value mean the model is right; the data sheet default in 0x3103 means a software reset restores the registers */
        v &= ~OV5640_SYS_CTRL0_SRST;
    }
    s->regs[a] = v;
    if (a == OV5640_IO_MIPI_CTRL00 || a == OV5640_FRAME_CTRL01) {
        ov5640_update_stream(s);
    }
}

static int ov5640_event(I2CSlave *i2c, enum i2c_event event)
{
    OV5640State *s = OV5640(i2c);

    if (event == I2C_START_SEND) {
        s->nbytes = 0;
    }
    return 0;
}

static uint8_t ov5640_recv(I2CSlave *i2c)
{
    OV5640State *s = OV5640(i2c);

    return ov5640_get(s, s->addr++);
}

static int ov5640_send(I2CSlave *i2c, uint8_t data)
{
    OV5640State *s = OV5640(i2c);

    if (s->nbytes < 2) {
        s->addr = s->nbytes ? (s->addr & 0xff00) | data : data << 8;
        s->nbytes++;
    } else {
        ov5640_put(s, s->addr++, data);
    }
    return 0;
}

static void ov5640_reset(DeviceState *dev)
{
    OV5640State *s = OV5640(dev);

    memset(s->regs, 0, sizeof(s->regs));
    s->addr = 0;
    s->nbytes = 0;
    s->streaming = false;
}

static const VMStateDescription vmstate_ov5640 = {
    .name = TYPE_OV5640,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, OV5640State),
        VMSTATE_UINT8_ARRAY(regs, OV5640State, 0x10000),
        VMSTATE_UINT16(addr, OV5640State),
        VMSTATE_UINT8(nbytes, OV5640State),
        VMSTATE_BOOL(streaming, OV5640State),
        VMSTATE_END_OF_LIST()
    },
};

static void ov5640_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(oc);

    k->event = ov5640_event;
    k->recv = ov5640_recv;
    k->send = ov5640_send;
    device_class_set_legacy_reset(dc, ov5640_reset);
    dc->vmsd = &vmstate_ov5640;
    dc->desc = "OmniVision OV5640 camera sensor (SCCB register stub)";
}

static const TypeInfo ov5640_info = {
    .name = TYPE_OV5640,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(OV5640State),
    .class_init = ov5640_class_init,
};

static void ov5640_register_types(void)
{
    type_register_static(&ov5640_info);
}

type_init(ov5640_register_types)
