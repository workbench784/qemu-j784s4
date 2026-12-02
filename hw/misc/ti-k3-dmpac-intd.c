/*
 * TI K3 DMPAC interrupt distributor (J784S4 DMPAC0_INTD_0, 0x0F401000)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 92_DMPAC0_INTD_0 (region CP_INTD_CFG_INTD_CFG, 119 registers; the event
 * bits in ti-k3-dmpac-intd-regs.c.inc, made by scripts/ti-k3-dmpac-intd.py);
 * TRM SPRUJ52E 6.7.2.4 (VPAC subsystem interrupts: the same CP_INTD block,
 * its ENABLE / ENABLE_CLR / STATUS / STATUS_CLR rules; 6.8 has no text on
 * the DMPAC INTD) and 12.2.3.3.4.1 (EOI); the TRM appendix J784S4
 * 20250628 sheets "Interrupts (inputs/outputs)" for DMPAC0_INTD_0; TI PDK
 * 11.02.02.10 cslr_intr_dmpac0_intd_0.h (input numbers) and the VHWA
 * drivers vhwa_m2mDofIntr.c / vhwa_m2mSdeIntr.c / vhwa_utils.c (how
 * software uses it). Only names and numbers are taken.
 *
 * Registers (offsets in the 4 KB window):
 * - REVISION 0x000: 6690A200h, read-only.
 * - EOI_REG 0x010: EOI_VECTOR (7:0) stored, R/W.
 * - INTR_VECTOR_REG 0x014 and INTR_VECTOR_REG_<LEVEL|PULSE>_DMPAC_OUT_<n>
 *   0xA80 + 4 (2 set + n): read-only, see the HW-VERIFY below.
 * - ENABLE_REG_<set>_DMPAC_OUT_<n>_<k> 0x100 + 0x38 set + 0x1C n + 4 k
 *   (set 0 LEVEL, 1 PULSE; line n 0-1; group k 0-6), write 1 to set;
 *   ENABLE_CLR_REG_... at + 0x200, write 1 to clear; both read the one
 *   enable state of that set, line and group.
 * - STATUS_REG_... 0x500 + ..., write 1 to set; STATUS_CLR_REG_... at
 *   + 0x200, write 1 to clear; both read the status.
 * Behaviour (TRM 6.7.2.4, the same CP_INTD block):
 * - an event "that has been mapped" is captured: a pulse-type input going
 *   0 -> 1 sets its STATUS bit in every set and line whose ENABLE bit is
 *   1 at that moment; it stays set until software clears it (STATUS_CLR)
 *   or sets it again (STATUS, write 1 to set, whatever ENABLE holds);
 * - a level-type input (TI: the bits whose STATUS field is read-only and
 *   that have no STATUS_CLR bit, inputs 48-51 HTS SPARE_PEND) reads 1 in
 *   STATUS while the input is high and that set and line enables it; writes
 *   to its STATUS / STATUS_CLR bit do nothing;
 * - line n (SYSTEM_INTR_LEVEL_OUT_n: GIC SPI_IN 206 + n and the other
 *   destinations, wired in hw/arm/ti-j784s4.c) is high while any STATUS &
 *   ENABLE bit of line n, either set, is 1.
 * - Reserved bits read 0 and take no write; reserved words read 0.
 * A system reset brings TI's reset values back (all 0 but REVISION).
 *
 * HW-VERIFY(dmpac): an INTD event sets STATUS only in the sets and lines that have it enabled at that moment, in the LEVEL set as well as in the PULSE set, and STATUS_CLR of a set clears that set's bit; TI: TRM 6.7.2.4 (VPAC's INTD, the same block) says STATUS captures events "that have been mapped" and that each line has a level and a pulse set for level and pulse inputs, while TI PDK's VHWA driver enables, reads and clears pulse events (frame done, PIPE_DONE, watchdog) in the LEVEL set (vhwa_m2mSdeIntr.c 196, 623-656); check: on an EVM run one PDK vhwa_sde_test frame with line 0, then read STATUS_REG_LEVEL_DMPAC_OUT_0_1 (0x0F401504) and STATUS_REG_PULSE_DMPAC_OUT_0_1 (0x0F40153C): the HTS PIPE_DONE bit set in the level set (and in the pulse set only if enabled there) and clearable at 0x0F401704 means the model is right
 * HW-VERIFY(dmpac): INTR_VECTOR_REG_<set>_DMPAC_OUT_<n> reads the input number (0-223) of the lowest STATUS & ENABLE bit of that set and line, 0 when none, and INTR_VECTOR_REG the lowest over both lines and sets; TI: sheet 92 gives only "Interrupt Vector", PDK's CPSW INTD text says the vector holds "the active and prioritized interrupts" and that its definition is configuration dependent; check: on an EVM with DMPAC powered write 2 to 0x0F401104 (enable group 1 bit 1, level line 0) and 2 to 0x0F401504 (set STATUS), then read 0x0F401A80 and 0x0F401014: 33 (21h) in both means the model is right
 * HW-VERIFY(dmpac): EOI_REG stores EOI_VECTOR and has no effect on the level lines; TI: TRM 12.2.3.3.4.1 (PCIe's CP_INTD) says EOI re-triggers a pulse output for a level input still high, and the appendix gives DMPAC0_INTD_0 level outputs only; check: on an EVM write 5 to 0x0F401010 and read it back: 5 means it is stored; a read of 0 means EOI_VECTOR is write-only
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-dmpac-intd.h"
#include "migration/vmstate.h"
#include "trace.h"

#include "ti-k3-dmpac-intd-regs.c.inc"

#define A_REVISION          0x000
#define A_EOI               0x010
#define A_INTR_VECTOR       0x014
#define A_ENABLE            0x100
#define A_STATUS            0x500
#define A_CLR_VIEW          0x200
#define A_VECTOR_LINE       0xa80
#define REVISION_VAL        0x6690a200u
#define EOI_MASK            0xffu
#define SET_STRIDE          0x38
#define LINE_STRIDE         0x1c
#define BLOCK_SIZE          (2 * SET_STRIDE)    /* 0x70 per kind */

#define G   TI_K3_DMPAC_INTD_GROUPS
#define IDX(set, n, k)      (((set) * TI_K3_DMPAC_INTD_LINES + (n)) * \
                             TI_K3_DMPAC_INTD_GROUPS + (k))
#define EN(s, set, n, k)    ((s)->enable[IDX(set, n, k)])
#define ST(s, set, n, k)    ((s)->status[IDX(set, n, k)])
#define NL  TI_K3_DMPAC_INTD_LINES
#define NS  TI_K3_DMPAC_INTD_SETS

/* the STATUS bits of set, line, group as software reads them */
static uint32_t intd_status(TIK3DmpacIntdState *s, int set, int n, int k)
{
    uint32_t lvl = dmpac_intd_group_level[k];

    return (ST(s, set, n, k) & ~lvl) |
           (s->input[k] & lvl & EN(s, set, n, k));
}

static uint32_t intd_pending(TIK3DmpacIntdState *s, int set, int n, int k)
{
    return intd_status(s, set, n, k) & EN(s, set, n, k);
}

static void intd_update(TIK3DmpacIntdState *s)
{
    for (int n = 0; n < NL; n++) {
        bool any = false;

        for (int set = 0; set < NS && !any; set++) {
            for (int k = 0; k < G && !any; k++) {
                any = intd_pending(s, set, n, k) != 0;
            }
        }
        qemu_set_irq(s->out[n], any);
    }
}

/* the lowest pending input of a set and line, -1 when none */
static int intd_lowest(TIK3DmpacIntdState *s, int set, int n)
{
    for (int k = 0; k < G; k++) {
        uint32_t p = intd_pending(s, set, n, k);

        if (p) {
            return 32 * k + ctz32(p);
        }
    }
    return -1;
}

static void intd_latch(TIK3DmpacIntdState *s, unsigned ev)
{
    int k = ev / 32;
    uint32_t bit = 1u << (ev % 32);

    for (int set = 0; set < NS; set++) {
        for (int n = 0; n < NL; n++) {
            if (EN(s, set, n, k) & bit) {
                ST(s, set, n, k) |= bit;
            }
        }
    }
}

static bool intd_event_valid(unsigned ev)
{
    return ev < TI_K3_DMPAC_INTD_EVENTS &&
           (dmpac_intd_group_mask[ev / 32] & (1u << (ev % 32)));
}

void ti_k3_dmpac_intd_event(TIK3DmpacIntdState *s, unsigned ev)
{
    if (!intd_event_valid(ev)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: no input %u\n", __func__, ev);
        return;
    }
    trace_ti_k3_dmpac_intd_event(ev, dmpac_intd_event_name[ev], 1);
    if (!(dmpac_intd_group_level[ev / 32] & (1u << (ev % 32)))) {
        intd_latch(s, ev);
    }
    intd_update(s);
}

static void intd_event_in(void *opaque, int ev, int level)
{
    TIK3DmpacIntdState *s = opaque;
    int k = ev / 32;
    uint32_t bit = 1u << (ev % 32);
    bool was = s->input[k] & bit;

    if (!intd_event_valid(ev)) {
        return;
    }
    trace_ti_k3_dmpac_intd_event(ev, dmpac_intd_event_name[ev], level);
    if (level) {
        s->input[k] |= bit;
    } else {
        s->input[k] &= ~bit;
    }
    if (level && !was && !(dmpac_intd_group_level[k] & bit)) {
        intd_latch(s, ev);
    }
    intd_update(s);
}

/* ENABLE / STATUS (and _CLR) offsets: kind 0 ENABLE, 1 STATUS */
static bool intd_decode(hwaddr off, int *kind, bool *clr, int *set, int *n,
                        int *k)
{
    hwaddr base;

    if (off >= A_ENABLE && off < A_ENABLE + 0x400) {
        *kind = 0;
        base = A_ENABLE;
    } else if (off >= A_STATUS && off < A_STATUS + 0x400) {
        *kind = 1;
        base = A_STATUS;
    } else {
        return false;
    }
    off -= base;
    *clr = off >= A_CLR_VIEW;
    off -= *clr ? A_CLR_VIEW : 0;
    if (off >= BLOCK_SIZE) {
        return false;
    }
    *set = off / SET_STRIDE;
    off %= SET_STRIDE;
    *n = off / LINE_STRIDE;
    *k = (off % LINE_STRIDE) / 4;
    return true;
}

static uint64_t intd_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3DmpacIntdState *s = opaque;
    int kind, set, n, k;
    bool clr;
    uint32_t val = 0;

    off &= ~3;
    if (intd_decode(off, &kind, &clr, &set, &n, &k)) {
        val = kind ? intd_status(s, set, n, k) : EN(s, set, n, k);
    } else if (off == A_REVISION) {
        val = REVISION_VAL;
    } else if (off == A_EOI) {
        val = s->eoi;
    } else if (off == A_INTR_VECTOR) {
        int best = -1;

        for (set = 0; set < NS; set++) {
            for (n = 0; n < NL; n++) {
                int v = intd_lowest(s, set, n);

                if (v >= 0 && (best < 0 || v < best)) {
                    best = v;
                }
            }
        }
        val = best < 0 ? 0 : best;
    } else if (off >= A_VECTOR_LINE && off < A_VECTOR_LINE + 16) {
        int i = (off - A_VECTOR_LINE) / 4;
        int v = intd_lowest(s, i / 2, i % 2);

        val = v < 0 ? 0 : v;
    }
    trace_ti_k3_dmpac_intd_read(off, val);
    return val;
}

static void intd_write(void *opaque, hwaddr off, uint64_t value,
                       unsigned size)
{
    TIK3DmpacIntdState *s = opaque;
    uint32_t val = value;
    int kind, set, n, k;
    bool clr;

    off &= ~3;
    trace_ti_k3_dmpac_intd_write(off, val);
    if (intd_decode(off, &kind, &clr, &set, &n, &k)) {
        uint32_t m = val & dmpac_intd_group_mask[k];

        if (kind == 0) {
            if (clr) {
                EN(s, set, n, k) &= ~m;
            } else {
                EN(s, set, n, k) |= m;
            }
        } else {
            m &= ~dmpac_intd_group_level[k];
            if (clr) {
                ST(s, set, n, k) &= ~m;
            } else {
                ST(s, set, n, k) |= m;
            }
        }
        intd_update(s);
    } else if (off == A_EOI) {
        s->eoi = val & EOI_MASK;
    }
}

static const MemoryRegionOps intd_ops = {
    .read = intd_read,
    .write = intd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ti_k3_dmpac_intd_reset(DeviceState *dev)
{
    TIK3DmpacIntdState *s = TI_K3_DMPAC_INTD(dev);

    memset(s->enable, 0, sizeof(s->enable));
    memset(s->status, 0, sizeof(s->status));
    s->eoi = 0;
    /* the inputs' levels are the sources' state, kept */
    intd_update(s);
}

static void ti_k3_dmpac_intd_init(Object *obj)
{
    TIK3DmpacIntdState *s = TI_K3_DMPAC_INTD(obj);

    memory_region_init_io(&s->iomem, obj, &intd_ops, s,
                          TYPE_TI_K3_DMPAC_INTD, TI_K3_DMPAC_INTD_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int n = 0; n < NL; n++) {
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->out[n]);
    }
    qdev_init_gpio_in_named(DEVICE(obj), intd_event_in, "event",
                            TI_K3_DMPAC_INTD_EVENTS);
}

static const VMStateDescription vmstate_ti_k3_dmpac_intd = {
    .name = TYPE_TI_K3_DMPAC_INTD,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(input, TIK3DmpacIntdState, G),
        VMSTATE_UINT32_ARRAY(enable, TIK3DmpacIntdState,
                             TI_K3_DMPAC_INTD_NWORDS),
        VMSTATE_UINT32_ARRAY(status, TIK3DmpacIntdState,
                             TI_K3_DMPAC_INTD_NWORDS),
        VMSTATE_UINT32(eoi, TIK3DmpacIntdState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_dmpac_intd_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_dmpac_intd_reset);
    dc->vmsd = &vmstate_ti_k3_dmpac_intd;
    dc->desc = "TI K3 DMPAC interrupt distributor (CP_INTD)";
}

static const TypeInfo ti_k3_dmpac_intd_types[] = {
    {
        .name = TYPE_TI_K3_DMPAC_INTD,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3DmpacIntdState),
        .instance_init = ti_k3_dmpac_intd_init,
        .class_init = ti_k3_dmpac_intd_class_init,
    },
};

DEFINE_TYPES(ti_k3_dmpac_intd_types)
