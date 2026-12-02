/*
 * TI K3 CBASS null-error reporting registers (<CBASS>_ERR)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - What a null error is: TRM SPRUJ52E 3.2.5 "Null Error Reporting": a
 *   transaction that addresses no slave in the address map returns an
 *   error; it is captured with its Route ID and address, an interrupt is
 *   raised, and "only one error can be captured until cleared by
 *   software". The "Null Error Reporting Registers" 3.2.5 points to are
 *   no section of the TRM (searched: null error|null slave|null_err over
 *   the TRM, register workbook and appendix text); the per-CBASS "_ERR"
 *   sheets of the register workbook J784S4_Registers_Public_20250808
 *   hold exactly what 3.2.5 lists (152-151 MAIN_CBASS_ERR, 008-7
 *   MCU_CBASS0/WKUP_CBASS0, the same layout in every _ERR sheet):
 *     0x00 ERR_PID (0x6600D101), 0x04 ERR_DESTINATION_ID (7:0 R/W),
 *     0x24 EXCEPTION_LOGGING_HEADER0 (31:24 TYPE_F "7 = CBASS", 7:0
 *     DEST_ID), 0x28 HEADER1 (23:16 CODE "0 = CBASS decode error"),
 *     0x2C DATA0 (address 31:0), 0x30 DATA1 (15:0 address 47:32),
 *     0x34 DATA2 (27:16 ROUTEID, 13 WRITE, 12 READ, 11 DEBUG,
 *     10 CACHEABLE, 9 PRIV, 8 SECURE, 7:0 PRIV_ID), 0x38 DATA3 (9:0
 *     BYTECNT), 0x50 ERR_INTR_RAW_STAT (W1TS), 0x54 ENABLED_STAT (W1TC),
 *     0x58 ENABLE_SET, 0x5C ENABLE_CLR, 0x60 ERR_EOI (15:0 R/W).
 *   All other offsets read 0, writes ignored (not listed: a reading).
 * - The interrupt: the appendix's interrupt sheet, source
 *   <CBASS>_DEFAULT_ERR_INTR_OUT_0 (the SoC wires it).
 *
 * Readings (TI gives the access types only, not when the log is
 * released):
 * - capture only while RAW_STAT is 0; it loads the headers and data and
 *   sets RAW_STAT. A second error while one is held still returns its
 *   error to the master but is not logged (3.2.5); it is counted in
 *   "held-count" (a model property, not a register), set to 0 by reset
 *   as the registers are;
 * - writing 1 to ENABLED_STAT clears RAW_STAT: the "cleared by software"
 *   of 3.2.5, and capture is rearmed. Writing 1 to RAW_STAT sets it (a
 *   software test, nothing logged). The log registers keep their values;
 * - the output is ENABLED_STAT, a level; EOI is stored and read back and
 *   re-evaluates the level.
 * No TI software we hold touches these blocks (searched U-Boot, Linux,
 * the SDK, PDK sciclient and osal, the TISCI documents; the DM/TIFS
 * firmware is binary): with the enable at its reset value 0 nothing a
 * guest sees changes.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-cbass-err.h"

#define R_PID           0x00
#define R_DEST_ID       0x04
#define R_HDR0          0x24
#define R_HDR1          0x28
#define R_DATA0         0x2c
#define R_DATA3         0x38
#define R_RAW           0x50
#define R_ENABLED       0x54
#define R_ENABLE_SET    0x58
#define R_ENABLE_CLR    0x5c
#define R_EOI           0x60

#define TYPE_F_CBASS    7

static void cbass_err_update(TIK3CbassErr *s)
{
    qemu_set_irq(s->irq, s->raw & s->enable & 1);
    /* the held error, enabled or not (WKUP_CTRL_MMR0 NONFW_CBA_ERR_STAT) */
    qemu_set_irq(s->err_out, s->raw & 1);
}

/* HW-VERIFY(bus): a CBASS null error is captured only while ERR_INTR_RAW_STAT bit 0 is 0; writing 1 to ERR_INTR_ENABLED_STAT clears the raw status and rearms the capture, a read of EXCEPTION_LOGGING_DATA3 does not; an error that arrives while one is held is not logged; TI: TRM SPRUJ52E 3.2.5 says only one error can be captured until cleared by software and the _ERR sheets (152-151 MAIN_CBASS0, 008-7 MCU/WKUP_CBASS0) give access types only; for the firewall exception loggers TI says a read of DATA3 clears the notification, a hint the other way; check: Linux on the EVM: devmem2 0x800 (a hole: bus error); devmem2 0x00b00050 reads 1 and devmem2 0x00b0002c reads 0x800; devmem2 0x900; 0x00b0002c still reads 0x800; read 0x00b00038 (DATA3), then 0x00b00050: still 1 if the model is right; devmem2 0x00b00054 w 1; 0x00b00050 reads 0; devmem2 0x900; 0x00b0002c reads 0x900 */
bool ti_k3_cbass_err_capture(TIK3CbassErr *s, const TIK3CbassErrInfo *e)
{
    if (s->raw & 1) {
        s->held++;
        return false;
    }
    s->hdr[0] = (TYPE_F_CBASS << 24) | (s->dest_id & 0xff);
    s->hdr[1] = 0;      /* GROUP 0, CODE 0: CBASS decode error */
    s->data[0] = (uint32_t)e->addr;
    s->data[1] = (e->addr >> 32) & 0xffff;
    s->data[2] = ((uint32_t)(e->routeid & 0xfff) << 16) |
                 (e->write ? 1 << 13 : 1 << 12) |
                 (e->debug ? 1 << 11 : 0) |
                 (e->cacheable ? 1 << 10 : 0) |
                 (e->priv ? 1 << 9 : 0) |
                 (e->secure ? 1 << 8 : 0) |
                 e->privid;
    s->data[3] = MIN(e->bytecnt, 0x3ff);
    s->raw = 1;
    cbass_err_update(s);
    return true;
}

static uint64_t cbass_err_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3CbassErr *s = opaque;

    switch (off) {
    case R_PID:
        return s->pid;
    case R_DEST_ID:
        return s->dest_id;
    case R_HDR0:
    case R_HDR1:
        return s->hdr[(off - R_HDR0) / 4];
    case R_DATA0 ... R_DATA3:
        return s->data[(off - R_DATA0) / 4];
    case R_RAW:
        return s->raw;
    case R_ENABLED:
        return s->raw & s->enable;
    case R_ENABLE_SET:
    case R_ENABLE_CLR:
        return s->enable;
    case R_EOI:
        return s->eoi;
    }
    return 0;
}

/* HW-VERIFY(bus): after the clear the null-error log registers (EXCEPTION_LOGGING_HEADER0/1, DATA0-3) keep the last captured values until the next capture; writing 1 to ERR_INTR_RAW_STAT sets the bit (and the interrupt if enabled) without loading the log; ERR_EOI stores its 16 bits and does nothing else; offsets the sheets do not list read 0; TI: silent (the _ERR sheets give the access types R, R/W1TS, R/W1TC and R/W only); check: Linux on the EVM: devmem2 0x800 (bus error), devmem2 0x00b00054 w 1 (clear); devmem2 0x00b0002c still reads 0x800 if the model is right; devmem2 0x00b00050 w 1: 0x00b00050 reads 1 and 0x00b0002c is unchanged; devmem2 0x00b00054 w 1; devmem2 0x00b00060 w 0x1234 reads back 0x1234 */
static void cbass_err_write(void *opaque, hwaddr off, uint64_t value,
                            unsigned size)
{
    TIK3CbassErr *s = opaque;

    switch (off) {
    case R_DEST_ID:
        s->dest_id = value & 0xff;
        return;
    case R_RAW:
        s->raw |= value & 1;
        break;
    case R_ENABLED:
        s->raw &= ~(value & 1);
        break;
    case R_ENABLE_SET:
        s->enable |= value & 1;
        break;
    case R_ENABLE_CLR:
        s->enable &= ~(value & 1);
        break;
    case R_EOI:
        s->eoi = value & 0xffff;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%" PRIx64 " to read-only "
                      "or unlisted offset 0x%" HWADDR_PRIx "\n",
                      object_get_canonical_path_component(OBJECT(s)),
                      value, off);
        return;
    }
    cbass_err_update(s);
}

static const MemoryRegionOps cbass_err_ops = {
    .read = cbass_err_read,
    .write = cbass_err_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void cbass_err_reset_hold(Object *obj, ResetType type)
{
    TIK3CbassErr *s = TI_K3_CBASS_ERR(obj);

    s->dest_id = 0;
    memset(s->hdr, 0, sizeof(s->hdr));
    memset(s->data, 0, sizeof(s->data));
    s->raw = 0;
    s->enable = 0;
    s->eoi = 0;
    s->held = 0;    /* "held-count" counts from reset: a choice */
    cbass_err_update(s);
}

static void cbass_err_init(Object *obj)
{
    TIK3CbassErr *s = TI_K3_CBASS_ERR(obj);

    memory_region_init_io(&s->iomem, obj, &cbass_err_ops, s,
                          TYPE_TI_K3_CBASS_ERR, TI_K3_CBASS_ERR_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(DEVICE(obj), &s->err_out,
                             TI_K3_CBASS_ERR_OUT, 1);
    object_property_add_uint32_ptr(obj, "held-count", &s->held,
                                   OBJ_PROP_FLAG_READ);
}

static const VMStateDescription vmstate_cbass_err = {
    .name = TYPE_TI_K3_CBASS_ERR,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(dest_id, TIK3CbassErr),
        VMSTATE_UINT32_ARRAY(hdr, TIK3CbassErr, 2),
        VMSTATE_UINT32_ARRAY(data, TIK3CbassErr, 4),
        VMSTATE_UINT32(raw, TIK3CbassErr),
        VMSTATE_UINT32(enable, TIK3CbassErr),
        VMSTATE_UINT32(eoi, TIK3CbassErr),
        VMSTATE_UINT32(held, TIK3CbassErr),
        VMSTATE_END_OF_LIST()
    },
};

static const Property cbass_err_properties[] = {
    DEFINE_PROP_UINT32("pid", TIK3CbassErr, pid, 0x6600d101),
};

static void cbass_err_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    rc->phases.hold = cbass_err_reset_hold;
    dc->vmsd = &vmstate_cbass_err;
    device_class_set_props(dc, cbass_err_properties);
    dc->user_creatable = false;
}

static const TypeInfo cbass_err_info = {
    .name = TYPE_TI_K3_CBASS_ERR,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3CbassErr),
    .instance_init = cbass_err_init,
    .class_init = cbass_err_class_init,
};

static void cbass_err_register_types(void)
{
    type_register_static(&cbass_err_info);
}

type_init(cbass_err_register_types)
