/*
 * TI RAT (Region Address Translation) SysBus device
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A RAT sits in front of a processor and translates accesses, which fall
 * into its address window, into 64-bit system addresses. Each entry maps
 * one aligned power-of-two region of the window onto a translated base;
 * enabled entries are modelled as MemoryRegion aliases into the target
 * address space.
 *
 * Where the window lies is not fixed. The "window-base" and "window-size"
 * properties place it, and the "window-root" resp. "target-root" links
 * select the address space the window is seen in and the one it
 * translates into. TI_RAT_NUM_ENTRIES gives the number of entries.
 * "pid" and "config" give what the revision and config registers read
 * (default the AM64x's).
 *
 * Register fields as TI's J784S4 TRM SPRUJ52E 6.3.4 gives them: CTRL_j
 * keeps EN (b31) and SIZE (5:0) only, TRANS_U_j UPPER (15:0) only, the
 * rest reserved (Tables 6-80, 6-86); all entry registers reset to 0. From
 * 0x804: DESTINATION_ID (7:0 R/W), EXCEPTION_LOGGING_CONTROL (DISABLE_INTR
 * b1, DISABLE_F b0, R/W), the logging HEADER0/1 and DATA0-3 (read only,
 * 0: no exception is ever logged here), EXCEPTION_PEND_SET/_CLEAR (b0,
 * W1S/W1C, both read the pending bit), EXCEPTION_ENABLE_SET/_CLEAR (b0,
 * W1S/W1C, both read the enable) and EOI_REG (15:0 R/W), Tables 6-88 to
 * 6-112.
 *
 * Exception logging (TRM 6.3.2.7.3, with "small-regions" set, as the
 * J784S4 sets it): a transaction that starts inside a region and ends
 * outside it, or the reverse, is a boundary crossing error. The Cortex-R5
 * AXI master never issues a transaction across a 32-byte boundary (ARM
 * DDI 0460D 9.3.6, "No transaction ever crosses a 32-byte boundary"), so
 * only a region smaller than 32 bytes can be crossed: such a region is
 * mapped as an I/O region over its aligned 32-byte block, which sees each
 * access whole and checks its first and last byte; regions of 32 bytes
 * and more stay aliases. "small-regions" also lets SIZE take every value
 * from 1 byte (TRM: "from a 1B space to a 4GB space"); without it (the
 * AM64x) regions under 4 KiB are refused as before. A crossing is logged
 * when DISABLE_F is 0 and no exception is pending: HEADER0 TYPE_F 4 (RAT),
 * SRC_ID from the "src-id" property (TRM: "a dedicated bootstrap"; the
 * J784S4 gives each core's RAT Source ID, TRM 5.5.30.2.1), DEST_ID from
 * DESTINATION_ID; HEADER1 CODE 1 (boundary crossing), GROUP 0; DATA0/1
 * the input address; DATA2 WRITE or READ, DEBUG, PRIV, SECURE from the
 * transaction, ROUTEID from it when it carries one, CACHEABLE and PRIV_ID
 * 0; DATA3 BYTECNT the access size. The pending bit is the log's status:
 * set by a logged crossing and by PEND_SET, cleared by PEND_CLEAR and by
 * a read of DATA3 (Table 6-102), the log registers keep their values; a
 * crossing while one is pending is not logged (counted in "exc_lost").
 * The interrupt (level, TRM 6.3.1.2 EXP_INTR) is PEND & ENABLE and not
 * DISABLE_INTR. EOI_REG is storage (Table 6-112: not functional for a
 * level interrupt).
 *
 * The crossing transaction is annulled (TRM 8.4.1.1: "annuls the
 * transaction as illegal"), logged or not: a write does not land, a read
 * returns 0. Readings (TI does not say): the initiator gets no bus error
 * (the R5F goes on, as TI's own crossing check in 6.3.2.7.3 expects it
 * to read the log); DISABLE_INTR masks the output, the pending bit is
 * still set. Not seen: a crossing made by one AXI burst that QEMU issues as
 * several accesses (LDM/STM, cache line fills): logged under -d unimp
 * when a region under 32 bytes is enabled.
 */

#include "qemu/osdep.h"
#include "exec/hwaddr.h"
#include "qemu/bitops.h"
#include "hw/core/qdev.h"
#include "hw/core/sysbus.h"
#include "system/address-spaces.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-routeid.h"
#include "qapi/error.h"
#include "qemu/units.h"
#include "hw/misc/ti-rat.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "trace.h"

/* Property defaults: the AM64x MCU R5F RAT window. */
#define TI_RAT_WINDOW_BASE 0x60000000ULL
#define TI_RAT_WINDOW_SIZE (2ULL * GiB)

#define RAT_PID 0x000
#define RAT_CONFIG 0x004

#define RAT_ENT_BASE 0x20
#define RAT_ENT_STRIDE 0x10

#define RAT_REG_CTRL 0x00
#define RAT_REG_BASE 0x04
#define RAT_REG_TRANS_L 0x08
#define RAT_REG_TRANS_H 0x0C

#define RAT_REGS_SIZE 0x1000
#define RAT_ENT_END (RAT_ENT_BASE + TI_RAT_NUM_ENTRIES * RAT_ENT_STRIDE)

/* TRM SPRUJ52E 6.3.4.3-6.3.4.19 */
#define RAT_CTRL_MASK           0x8000003fu     /* EN, SIZE */
#define RAT_TRANS_U_MASK        0x0000ffffu     /* UPPER */
#define RAT_DESTINATION_ID      0x804
#define RAT_EXC_LOG_CTRL        0x820
#define RAT_EXC_LOG_HEADER0     0x824
#define RAT_EXC_LOG_HEADER1     0x828
#define RAT_EXC_LOG_DATA0       0x82c
#define RAT_EXC_LOG_DATA3       0x838
#define RAT_EXC_PEND_SET        0x840
#define RAT_EXC_PEND_CLEAR      0x844
#define RAT_EXC_ENABLE_SET      0x848
#define RAT_EXC_ENABLE_CLEAR    0x84c
#define RAT_EOI_REG             0x850

#define RAT_EXC_DISABLE_F       BIT(0)
#define RAT_EXC_DISABLE_INTR    BIT(1)
#define RAT_EXC_TYPE_RAT        4
#define RAT_EXC_CODE_CROSSING   1

/* HW-VERIFY(r5f): the RAT exception interrupt is a level (PEND AND ENABLE) that needs no EOI_REG write to rise again; TI: TRM SPRUJ52E 8.4.1.2 has software write RAT_EOI_REG so that the next interrupt "pulse" is produced, while TRM 6.3.1.2 (EXP_INTR a level) and Table 6-112 (EOI not functional for a level) give a level; check: MCU R5FSS0 core 0, provoke two boundary crossings with a PEND_CLEAR between them and no EOI_REG write, watch MCU VIM input 146 raw status: a second rise without EOI means the level reading holds. */
/* HW-VERIFY(r5f): the RAT's EXCEPTION_LOGGING_CONTROL DISABLE_INTR (bit 1) only masks the interrupt output: a crossing still sets the pending bit and loads the log; CACHEABLE (bit 10) and PRIV_ID (7:0) of DATA2 log 0; TI: TRM SPRUJ52E 6.3.4.8 to 6.3.4.19 give the fields; the effect of DISABLE_INTR on the pending bit and the CACHEABLE and PRIV_ID values at the RAT are not said; check: MCU R5FSS0 core 0: write 0x40f90820 = 2, provoke a crossing (a 4-byte region and an STRD into it), read 0x40f90840 (EXCEPTION_PEND_SET) and 0x40f90834 (DATA2): the model is right if bit 0 of the first reads 1 and bits 10 and 7:0 of the second are 0 */
static void ti_rat_update_irq(TIRATState *s)
{
    qemu_set_irq(s->irq, s->exc_pend && s->exc_en &&
                         !(s->exc_ctrl & RAT_EXC_DISABLE_INTR));
}

/* Input address of the start of entry @e's applied mapping. */
static hwaddr ti_rat_entry_start(TIRATState *s, TIRATEntry *e)
{
    return s->window_base + e->map_off;
}

/* The first mapped entry holding input address @a, or NULL. */
static TIRATEntry *ti_rat_match(TIRATState *s, hwaddr a)
{
    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        TIRATEntry *e = &s->ent[i];
        hwaddr st = ti_rat_entry_start(s, e);

        if (e->inserted && a >= st && a - st < e->size) {
            return e;
        }
    }
    return NULL;
}

static void ti_rat_log_crossing(TIRATState *s, hwaddr a, unsigned size,
                                MemTxAttrs attrs, bool write)
{
    uint16_t rid = 0;

    if (s->exc_ctrl & RAT_EXC_DISABLE_F) {
        return;
    }
    if (s->exc_pend) {
        s->exc_lost++;
        return;
    }
    ti_k3_routeid_get(attrs, &rid);
    s->exc_hdr[0] = (RAT_EXC_TYPE_RAT << 24) | ((s->src_id & 0xffff) << 8) |
                    (s->dest_id & 0xff);
    s->exc_hdr[1] = RAT_EXC_CODE_CROSSING << 16;
    s->exc_data[0] = (uint32_t)a;
    s->exc_data[1] = (a >> 32) & 0xffff;
    s->exc_data[2] = ((uint32_t)(rid & 0xfff) << 16) |
                     (write ? BIT(13) : BIT(12)) |
                     (attrs.debug ? BIT(11) : 0) |
                     (attrs.user ? 0 : BIT(9)) |
                     (attrs.secure ? BIT(8) : 0);
    s->exc_data[3] = size & 0x3ff;
    s->exc_pend = 1;
    ti_rat_update_irq(s);
}

/*
 * An access of @size bytes at offset @off in the 32-byte block guarded by
 * @e: checked for crossing; a crossing is annulled (a write dropped, a
 * read 0), any other access carried out as its region translates it.
 */
/* HW-VERIFY(r5f): a RAT boundary-crossing access is annulled with no bus error: a store does not reach memory, a load returns 0 and the R5F goes on; TI: TRM SPRUJ52E 8.4.1.1 says RAT annuls such a transaction as illegal, raises an interrupt and logs it, 6.3.2.7.3 only that it is flagged and logged; neither says what response the initiator gets; check: MCU R5FSS0 core 0 (test code or JTAG): program region 0 as 4 bytes (0x40f90024 = an unused input address B, 0x40f90028 and 0x40f9002c = a DDR target T, 0x40f90020 = 0x80000002), fill T..T+7 with a known pattern from the A72, run one 8-byte store (STRD) at B, then read T..T+7 from the A72: the model is right if the pattern is unchanged, 0x40f90838 (EXCEPTION_LOGGING_DATA3) reads 8 and the core took no data abort */
static MemTxResult ti_rat_guard_access(TIRATEntry *ge, hwaddr off,
                                       uint64_t *data, unsigned size,
                                       MemTxAttrs attrs, bool write)
{
    TIRATState *s = ge->rat;
    hwaddr a = (ti_rat_entry_start(s, ge) & ~(hwaddr)(TI_RAT_GUARD_BLOCK - 1))
               + off;
    TIRATEntry *first = ti_rat_match(s, a);
    TIRATEntry *last = ti_rat_match(s, a + size - 1);
    hwaddr out = first ? first->trans_base + (a - ti_rat_entry_start(s, first))
                       : a;
    uint8_t buf[8];

    if (first != last) {
        /* TRM 8.4.1.1: annulled as illegal, logged (6.3.2.7.3) */
        ti_rat_log_crossing(s, a, size, attrs, write);
        if (!write) {
            *data = 0;
        }
        return MEMTX_OK;
    }
    if (write) {
        stn_le_p(buf, size, *data);
        return address_space_write(&s->target_as, out, attrs, buf, size);
    }
    MemTxResult r = address_space_read(&s->target_as, out, attrs, buf, size);
    *data = ldn_le_p(buf, size);
    return r;
}

static MemTxResult ti_rat_guard_read(void *opaque, hwaddr off, uint64_t *data,
                                     unsigned size, MemTxAttrs attrs)
{
    return ti_rat_guard_access(opaque, off, data, size, attrs, false);
}

static MemTxResult ti_rat_guard_write(void *opaque, hwaddr off, uint64_t data,
                                      unsigned size, MemTxAttrs attrs)
{
    return ti_rat_guard_access(opaque, off, &data, size, attrs, true);
}

static const MemoryRegionOps ti_rat_guard_ops = {
    .read_with_attrs = ti_rat_guard_read,
    .write_with_attrs = ti_rat_guard_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .valid.unaligned = true,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
    .impl.unaligned = true,
};

/* Whether @e is (to be) mapped by its guard rather than its alias. */
static bool ti_rat_guarded(TIRATState *s, TIRATEntry *e)
{
    return s->small_regions && e->size < TI_RAT_GUARD_BLOCK;
}

static void ti_rat_unmap(TIRATState *s, TIRATEntry *e)
{
    if (!e->inserted) {
        return;
    }
    if (ti_rat_guarded(s, e)) {
        memory_region_del_subregion(&s->window_container, &e->guard);
    } else {
        memory_region_del_subregion(&s->window_container, &e->alias);
        memory_region_set_enabled(&e->alias, false);
    }
    e->inserted = false;
}

/* Map @e from its applied map_off, size and trans_base. */
static void ti_rat_map(TIRATState *s, TIRATEntry *e)
{
    if (ti_rat_guarded(s, e)) {
        memory_region_add_subregion_overlap(&s->window_container,
            e->map_off & ~(hwaddr)(TI_RAT_GUARD_BLOCK - 1), &e->guard, 0);
    } else {
        memory_region_add_subregion(&s->window_container, e->map_off,
                                    &e->alias);
        memory_region_set_alias_offset(&e->alias, e->trans_base);
        memory_region_set_size(&e->alias, e->size);
        memory_region_set_enabled(&e->alias, true);
    }
    e->inserted = true;
}

static void ti_rat_apply_entry(TIRATState *s, TIRATEntry *e)
{
    bool en = (e->ctrl_reg & BIT(31)) != 0;

    uint64_t shift = e->ctrl_reg & 0x3f;
    uint64_t size = (shift >= 63) ? 0 : (1ULL << shift);

    hwaddr source_addr = (hwaddr)e->base_reg;
    hwaddr dest_addr = (hwaddr)e->transl_reg | ((hwaddr)e->transh_reg << 32);

    /* Validate before aliases are changed. */
    if (!en) {
        trace_rat_disable_region(e->idx);
        memory_region_transaction_begin();
        ti_rat_unmap(s, e);
        memory_region_transaction_commit();
        return;
    }

    if (size == 0 || (!s->small_regions && size < 0x1000)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "RAT %u: size too small: 0x%" PRIx64 "\n", e->idx, size);
        return;
    }

    if (source_addr < s->window_base ||
        (source_addr - s->window_base) + size > s->window_size) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "RAT %u: source outside window: 0x%" HWADDR_PRIx "\n",
                      e->idx, source_addr);
        return;
    }

    trace_rat_enable_region(e->idx, size, source_addr, dest_addr);

    /* Remove the old mapping (alias or guard), then map anew. */
    memory_region_transaction_begin();
    ti_rat_unmap(s, e);
    e->size = size;
    e->map_off = source_addr - s->window_base;
    e->trans_base = dest_addr;
    ti_rat_map(s, e);
    memory_region_transaction_commit();
    if (ti_rat_guarded(s, e)) {
        qemu_log_mask(LOG_UNIMP,
                      "RAT %u: region of %" PRIu64 " bytes: a crossing made "
                      "by one burst (LDM/STM, cache line fill) is not seen "
                      "as one transaction and not logged\n", e->idx, size);
    }
}

static uint64_t ti_rat_read(void *opaque, hwaddr off, unsigned size)
{
    TIRATState *s = opaque;
    int entry;
    int rel_offset;

    if (off == RAT_PID) {
        return s->pid;
    }

    if (off == RAT_CONFIG) {
        return s->config;
    }

    switch (off) {
    case RAT_DESTINATION_ID:
        return s->dest_id;
    case RAT_EXC_LOG_CTRL:
        return s->exc_ctrl;
    case RAT_EXC_LOG_HEADER0:
    case RAT_EXC_LOG_HEADER1:
        return s->exc_hdr[(off - RAT_EXC_LOG_HEADER0) / 4];
    case RAT_EXC_LOG_DATA0 ... RAT_EXC_LOG_DATA3:
        return s->exc_data[(off - RAT_EXC_LOG_DATA0) / 4];
    case RAT_EXC_PEND_SET:
    case RAT_EXC_PEND_CLEAR:
        return s->exc_pend;
    case RAT_EXC_ENABLE_SET:
    case RAT_EXC_ENABLE_CLEAR:
        return s->exc_en;
    case RAT_EOI_REG:
        return s->eoi;
    }

    if (off < RAT_ENT_BASE || off >= RAT_ENT_END) {
        qemu_log_mask(LOG_UNIMP,
                      "TI-RAT: read of unmodelled offset 0x%" PRIx64 "\n",
                      off);
        return 0;
    }

    entry = (off - RAT_ENT_BASE) / RAT_ENT_STRIDE;
    rel_offset = (off - RAT_ENT_BASE) % RAT_ENT_STRIDE;
    assert(entry < TI_RAT_NUM_ENTRIES);
    trace_rat_read_entry(entry, rel_offset, off);

    switch (rel_offset) {
    case RAT_REG_CTRL:
        return s->ent[entry].ctrl_reg;
    case RAT_REG_BASE:
        return s->ent[entry].base_reg;
    case RAT_REG_TRANS_L:
        return s->ent[entry].transl_reg;
    case RAT_REG_TRANS_H:
        return s->ent[entry].transh_reg;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "TI-RAT: invalid entry read offset 0x%x\n", rel_offset);
        break;
    }

    return 0;
}

static void ti_rat_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIRATState *s = opaque;
    int entry;
    int rel_offset;

    switch (off) {
    case RAT_PID:
    case RAT_CONFIG:
    case RAT_EXC_LOG_HEADER0 ... RAT_EXC_LOG_DATA3:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "TI-RAT: write to read-only offset 0x%" PRIx64 "\n",
                      off);
        return;
    case RAT_DESTINATION_ID:
        s->dest_id = val & 0xff;
        return;
    case RAT_EXC_LOG_CTRL:
        s->exc_ctrl = val & 0x3;
        ti_rat_update_irq(s);
        return;
    case RAT_EXC_PEND_SET:
        s->exc_pend |= val & 1;
        ti_rat_update_irq(s);
        return;
    case RAT_EXC_PEND_CLEAR:
        s->exc_pend &= ~(val & 1);
        ti_rat_update_irq(s);
        return;
    case RAT_EXC_ENABLE_SET:
        s->exc_en |= val & 1;
        ti_rat_update_irq(s);
        return;
    case RAT_EXC_ENABLE_CLEAR:
        s->exc_en &= ~(val & 1);
        ti_rat_update_irq(s);
        return;
    case RAT_EOI_REG:
        s->eoi = val & 0xffff;
        return;
    }
    if (off < RAT_ENT_BASE || off >= RAT_ENT_END) {
        qemu_log_mask(LOG_UNIMP,
                      "TI-RAT: write of unmodelled offset 0x%" PRIx64
                      " = 0x%" PRIx64 "\n", off, val);
        return;
    }

    entry = (off - RAT_ENT_BASE) / RAT_ENT_STRIDE;
    rel_offset = (off - RAT_ENT_BASE) % RAT_ENT_STRIDE;

    assert(entry < TI_RAT_NUM_ENTRIES);
    TIRATEntry *e = &s->ent[entry];

    switch (rel_offset) {
    case RAT_REG_CTRL:
        e->ctrl_reg = val & RAT_CTRL_MASK;
        break;
    case RAT_REG_BASE:
        e->base_reg = val;
        break;
    case RAT_REG_TRANS_L:
        e->transl_reg = val;
        break;
    case RAT_REG_TRANS_H:
        e->transh_reg = val & RAT_TRANS_U_MASK;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "TI-RAT: invalid entry write offset 0x%x\n", rel_offset);
        break;
    }

    ti_rat_apply_entry(s, e);
}

/* A read of DATA3 releases the log (Table 6-102); a debugger's does not. */
static MemTxResult ti_rat_read_with_attrs(void *opaque, hwaddr off,
                                          uint64_t *data, unsigned size,
                                          MemTxAttrs attrs)
{
    TIRATState *s = opaque;

    *data = ti_rat_read(opaque, off, size);
    if (off == RAT_EXC_LOG_DATA3 && !attrs.debug) {
        s->exc_pend = 0;
        ti_rat_update_irq(s);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps ti_rat_ops = {
    .read_with_attrs = ti_rat_read_with_attrs,
    .write = ti_rat_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    /* an R5's STRD is one 8-byte access: split into two words */
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void ti_rat_reset(DeviceState *dev)
{
    TIRATState *s = TI_RAT(dev);

    s->ctrl = 0;
    s->dest_id = 0;
    s->exc_ctrl = 0;
    s->exc_pend = 0;
    s->exc_en = 0;
    s->eoi = 0;
    memset(s->exc_hdr, 0, sizeof(s->exc_hdr));
    memset(s->exc_data, 0, sizeof(s->exc_data));
    s->exc_lost = 0;
    ti_rat_update_irq(s);

    memory_region_transaction_begin();
    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        TIRATEntry *e = &s->ent[i];

        ti_rat_unmap(s, e);
        e->idx = i;
        e->ctrl_reg = 0;
        e->base_reg = 0;
        e->transl_reg = 0;
        e->transh_reg = 0;
        e->trans_base = 0;
        e->size = 0x0;
        memory_region_set_enabled(&e->alias, false);
    }
    memory_region_transaction_commit();
}

/*
 * The registers and the applied mapping are migrated apart: a rejected
 * write (too small, outside the window) leaves the earlier alias in place,
 * so the mapping is not a function of the registers alone.
 */
static int ti_rat_pre_load(void *opaque)
{
    TIRATState *s = opaque;

    memory_region_transaction_begin();
    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        ti_rat_unmap(s, &s->ent[i]);
    }
    memory_region_transaction_commit();
    return 0;
}

static int ti_rat_post_load(void *opaque, int version_id)
{
    TIRATState *s = opaque;

    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        TIRATEntry *e = &s->ent[i];

        if (e->inserted && (e->size == 0 ||
                            (!s->small_regions && e->size < 0x1000) ||
                            e->size > s->window_size ||
                            e->map_off > s->window_size - e->size)) {
            return -EINVAL;
        }
    }
    memory_region_transaction_begin();
    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        TIRATEntry *e = &s->ent[i];

        if (e->inserted) {
            ti_rat_map(s, e);
        }
    }
    memory_region_transaction_commit();
    return 0;
}

static const VMStateDescription vmstate_ti_rat_entry = {
    .name = "ti-rat/entry",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl_reg, TIRATEntry),
        VMSTATE_UINT32(base_reg, TIRATEntry),
        VMSTATE_UINT32(transl_reg, TIRATEntry),
        VMSTATE_UINT32(transh_reg, TIRATEntry),
        VMSTATE_BOOL(inserted, TIRATEntry),
        VMSTATE_UINT64(trans_base, TIRATEntry),
        VMSTATE_UINT64(size, TIRATEntry),
        VMSTATE_UINT64(map_off, TIRATEntry),
        VMSTATE_END_OF_LIST()
    },
};

/* The registers from 0x804 (TRM SPRUJ52E 6.3.4.7-6.3.4.19). */
static const VMStateDescription vmstate_ti_rat_exc = {
    .name = TYPE_TI_RAT "/exception",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(dest_id, TIRATState),
        VMSTATE_UINT32(exc_ctrl, TIRATState),
        VMSTATE_UINT32(exc_pend, TIRATState),
        VMSTATE_UINT32(exc_en, TIRATState),
        VMSTATE_UINT32(eoi, TIRATState),
        VMSTATE_UINT32_ARRAY(exc_hdr, TIRATState, 2),
        VMSTATE_UINT32_ARRAY(exc_data, TIRATState, 4),
        VMSTATE_UINT32(exc_lost, TIRATState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_rat = {
    .name = TYPE_TI_RAT,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = ti_rat_pre_load,
    .post_load = ti_rat_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, TIRATState),
        VMSTATE_STRUCT_ARRAY(ent, TIRATState, TI_RAT_NUM_ENTRIES, 1,
                             vmstate_ti_rat_entry, TIRATEntry),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_rat_exc,
        NULL
    },
};

static void ti_rat_realize(DeviceState *dev, Error **errp)
{
    TIRATState *s = TI_RAT(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    if (!s->window_root) {
        error_setg(errp, "ti-rat: property 'window-root' must be set");
        return;
    }
    if (!s->target_root) {
        error_setg(errp, "ti-rat: property 'target-root' must be set");
        return;
    }
    /* Register block is separate from the translated window. */
    memory_region_init_io(&s->regs_mmio, OBJECT(s), &ti_rat_ops, s,
                          "ti-rat-regs", RAT_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->regs_mmio);
    sysbus_init_irq(sbd, &s->irq);
    address_space_init(&s->target_as, s->target_root, "ti-rat-target");

    memory_region_init(&s->window_container, OBJECT(s), "ti-rat-window",
                       s->window_size);
    memory_region_add_subregion(s->window_root, s->window_base,
                                &s->window_container);

    for (int i = 0; i < TI_RAT_NUM_ENTRIES; i++) {
        g_autofree char *name = g_strdup_printf("ti-rat-alias[%d]", i);
        memory_region_init_alias(&s->ent[i].alias, OBJECT(s), name,
                                 s->target_root, 0, 0x1000);
        memory_region_set_enabled(&s->ent[i].alias, false);
        g_autofree char *gname = g_strdup_printf("ti-rat-guard[%d]", i);
        s->ent[i].rat = s;
        memory_region_init_io(&s->ent[i].guard, OBJECT(s), &ti_rat_guard_ops,
                              &s->ent[i], gname, TI_RAT_GUARD_BLOCK);
    }

    ti_rat_reset(dev);
}

static const Property ti_rat_props[] = {
    DEFINE_PROP_UINT64("window-base", TIRATState, window_base,
                       TI_RAT_WINDOW_BASE),
    DEFINE_PROP_UINT64("window-size", TIRATState, window_size,
                       TI_RAT_WINDOW_SIZE),
    DEFINE_PROP_UINT32("pid", TIRATState, pid, 0x66804100),
    DEFINE_PROP_UINT32("config", TIRATState, config, 0x00300110),
    DEFINE_PROP_UINT32("src-id", TIRATState, src_id, 0),
    DEFINE_PROP_BOOL("small-regions", TIRATState, small_regions, false),
    DEFINE_PROP_LINK("target-root", TIRATState, target_root, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_LINK("window-root", TIRATState, window_root, TYPE_MEMORY_REGION,
                     MemoryRegion *),
};

static void ti_rat_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = ti_rat_realize;
    device_class_set_legacy_reset(dc, ti_rat_reset);
    device_class_set_props(dc, ti_rat_props);
    dc->vmsd = &vmstate_ti_rat;
}

static const TypeInfo ti_rat_info = {
    .name = TYPE_TI_RAT,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIRATState),
    .class_init = ti_rat_class_init,
};

static void ti_rat_register_types(void)
{
    type_register_static(&ti_rat_info);
}

type_init(ti_rat_register_types);
