/*
 * TI K3 R5FSS Vectored Interrupt Manager (VIM), as on the J784S4
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - TI's J784S4 TRM SPRUJ52E (revised September 2025), 6.3.2.6 "R5FSS
 *   Vectored Interrupt Manager (VIM)" and 6.3.3 "R5FSS_VIM Registers"
 *   (Tables 6-27 to 6-29 and the field tables after them): 512 inputs
 *   per core, 4-bit priority (0 highest), IRQ or FIQ per input, level or
 *   pulse per input, one 30-bit vector per input, PID 0x60900001, INFO
 *   0x200. Private to its core: MCU_R5FSS_VIC_CFG at 0x40f80000 for the
 *   MCU R5FSS, R5FSS_VIC_CFG at 0x0ff80000 for the MAIN R5FSSs.
 * - Offsets cross-checked with TI's MCU+ SDK (AM64x, same VIM IP),
 *   source/kernel/nortos/dpl/r5/HwiP_armv7r_vim.h on GitHub
 *   TexasInstruments/mcupsdk-core, branch next (read 2026-11-28).
 *
 * Model
 * -----
 * Register file with the TRM's read-backs, and the interrupt core:
 * inputs set RAW (on a rising edge; an input that is still high when
 * software clears it is latched again, whatever INTTYPE says: INTTYPE is
 * storage only, TRM Table 6-67), STS = RAW & enable,
 * IRQSTS/FIQSTS split STS by INTMAP, PRIIRQ/PRIFIQ give the highest
 * priority pending one (lowest number at equal priority) above the
 * priority of the active one. Reading IRQVEC/FIQVEC makes it active
 * (pushes the one before) and returns its vector; writing pops. The
 * IRQ and FIQ outputs follow PRIIRQ.VALID and PRIFIQ.VALID.
 *
 * VIC port (with the QOM link "cpu"): when the R5 takes an IRQ exception
 * with SCTLR.VE set, the VIM acknowledges the highest priority pending
 * IRQ, as a read of IRQVEC would, and the core branches to its vector
 * instead of 0x18 (Cortex-R5 TRM, VIC port: the core acknowledges and
 * takes the address from the VIM when it takes the IRQ). TI's PDK
 * FreeRTOS (ipc_echo_test on the MAIN R5) depends on it: its handler
 * reads ACTIRQ first and ends with a write to IRQVEC, never reading
 * IRQVEC. Without the link, software must read IRQVEC.
 *
 * Not modelled: the VIC port's timing (the acknowledge happens at once
 * as the exception is taken, the address bus handshake isn't
 * modelled); lockstep and the bus compare interrupt. Reserved offsets
 * read 0 and are logged as guest errors.
 *
 * VIM RAM ECC (TRM 6.3.2.6.6, 12.10.6.2.7.4.3): errors are injected
 * through the core's R5FSS ECC aggregator, RAM ID 27 (TRM Table 6-24):
 * the SoC passes each write of that RAM's ECC_CTRL, with ECC_ERR_CTRL1's
 * row, to ti_k3_vim_ecc_inject(). While FORCE_DED is set, a vector load
 * (IRQVEC, FIQVEC, the VIC port) of the row's vector, or of any vector
 * with FORCE_N_ROW, gives DEDVEC; the interrupt keeps its own number and
 * priority (6.3.2.6.6 Note). FORCE_SEC: corrected, the vector as stored.
 * With ERROR_ONCE the force ends after the first such load. Readings (TI
 * does not say): the row is the vector number (the VIM RAM is "512 words",
 * 6.3.2.6.4); FORCE_DED and FORCE_SEC together act as DED; a debugger's
 * read of IRQVEC/FIQVEC does not use the force up; an MMR read of
 * VEC_INT_j is not a vector load. Not done: the aggregator's own report
 * (ERR_STAT, its status and SEC/DED interrupts; ti-k3-safety is a stub
 * there) and its ECC_CTRL force bits clearing themselves after an
 * ERROR_ONCE error: said under -d unimp at the injection.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/intc/ti-k3-vim.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "target/arm/cpu.h"

#define VIM_PID             0x000
#define VIM_INFO            0x004
#define VIM_PRIIRQ          0x008
#define VIM_PRIFIQ          0x00c
#define VIM_IRQGSTS         0x010
#define VIM_FIQGSTS         0x014
#define VIM_IRQVEC          0x018
#define VIM_FIQVEC          0x01c
#define VIM_ACTIRQ          0x020
#define VIM_ACTFIQ          0x024
#define VIM_DEDVEC          0x030
#define VIM_GROUP_BASE      0x400   /* + 0x20 * group */
#define VIM_GROUP_END       (VIM_GROUP_BASE + 0x20 * TI_K3_VIM_NUM_GROUPS)
#define VIM_PRI_BASE        0x1000  /* + 4 * interrupt */
#define VIM_VEC_BASE        0x2000  /* + 4 * interrupt */

#define G_RAW               0x00
#define G_STS               0x04
#define G_EN_SET            0x08
#define G_EN_CLR            0x0c
#define G_IRQSTS            0x10
#define G_FIQSTS            0x14
#define G_INTMAP            0x18
#define G_INTTYPE           0x1c

#define VIM_PID_VAL         0x60900001
#define VIM_VALID           (1U << 31)
#define VIM_NONE            0           /* no active interrupt */

static uint32_t vim_sts(TIK3VimState *s, int g)
{
    return s->raw[g] & s->en[g];
}

/* Highest priority pending IRQ (fiq false) or FIQ, as PRIIRQ/PRIFIQ. */
static uint32_t vim_pri(TIK3VimState *s, bool fiq)
{
    uint32_t act = fiq ? (s->fiq_depth ? s->fiq_act[0] : VIM_NONE)
                       : (s->irq_depth ? s->irq_act[0] : VIM_NONE);
    unsigned limit = (act & VIM_VALID) ? (act >> 16) & 0xf : 16;
    unsigned best_pri = 16;
    int best = -1;

    for (int g = 0; g < TI_K3_VIM_NUM_GROUPS; g++) {
        uint32_t p = vim_sts(s, g) & (fiq ? s->map[g] : ~s->map[g]);

        while (p) {
            int n = g * 32 + ctz32(p);

            p &= p - 1;
            if (s->pri[n] < best_pri && s->pri[n] < limit) {
                best_pri = s->pri[n];
                best = n;
            }
        }
    }
    if (best < 0) {
        return 0;
    }
    return VIM_VALID | (best_pri << 16) | best;
}

static void vim_update(TIK3VimState *s)
{
    qemu_set_irq(s->irq, !!(vim_pri(s, false) & VIM_VALID));
    qemu_set_irq(s->fiq, !!(vim_pri(s, true) & VIM_VALID));
}

/*
 * An input still high is latched again after software clears it, pulse
 * or level alike: TRM SPRUJ52E 6.3.3.19 (Table 6-67) gives INTTYPE as
 * information only, changing nothing in how the VIM works, which treats
 * pulse and level inputs the same; and 6.3.2.6.9.1 step 3b: a source still
 * holding its level means a further interrupt is pending.
 */
static void vim_clear(TIK3VimState *s, int g, uint32_t bits)
{
    s->raw[g] &= ~bits;
    s->raw[g] |= bits & s->level[g];
}

static void vim_set_input(void *opaque, int n, int level)
{
    TIK3VimState *s = opaque;
    int g = n / 32;
    uint32_t bit = 1U << (n % 32);

    if (level && !(s->level[g] & bit)) {
        s->raw[g] |= bit;
    }
    s->level[g] = level ? s->level[g] | bit : s->level[g] & ~bit;
    vim_update(s);
}

#define VIM_ECC_FORCE_SEC   BIT(3)
#define VIM_ECC_FORCE_DED   BIT(4)
#define VIM_ECC_FORCE_N_ROW BIT(5)
#define VIM_ECC_ERROR_ONCE  BIT(6)

void ti_k3_vim_ecc_inject(TIK3VimState *s, uint32_t ctrl, uint32_t row)
{
    s->ecc_ctrl = ctrl & (VIM_ECC_FORCE_SEC | VIM_ECC_FORCE_DED |
                          VIM_ECC_FORCE_N_ROW | VIM_ECC_ERROR_ONCE);
    s->ecc_row = row;
    if (s->ecc_ctrl & (VIM_ECC_FORCE_SEC | VIM_ECC_FORCE_DED)) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-vim: VIM RAM ECC %s forced: the "
                      "aggregator's ERR_STAT, status and interrupts do not "
                      "report it\n",
                      ctrl & VIM_ECC_FORCE_DED ? "DED" : "SEC");
    }
}

void ti_k3_vim_set_ecc_report(TIK3VimState *s,
                              void (*fn)(void *opaque, uint32_t row),
                              void *opaque)
{
    s->ecc_report = fn;
    s->ecc_report_opaque = opaque;
}

/*
 * Vector @n as a vector load reads it: DEDVEC under a forced double-bit
 * error. @load: a real load (uses up an ERROR_ONCE force).
 */
/* HW-VERIFY(r5f): VIM RAM ECC injection: the ECC_ERR_CTRL1 row of RAM ID 27 is the interrupt number whose vector load returns DEDVEC, and FORCE_SEC together with FORCE_DED acts as a double-bit error; TI: TRM 6.3.2.6.6 says a double-bit error in the vector RAM makes the VIM supply DEDVEC and 6.3.2.6.4 calls the VIM RAM 512 words; the row-to-interrupt mapping and the SEC plus DED case are not stated (readings); check: from code on the MCU R5 (interrupt 10 as the example, a software-set VIM input): write DEDVEC 0x40F80030 and VEC_INT_10 0x40F82028 with two different handler addresses, then in the core's ECC aggregator at 0x40080000 select the VIM RAM (ECC_VECTOR 0x40080008 = 27), write row 10 to ECC_ERR_CTRL1 0x40080018 and FORCE_DED (bit 4) to ECC_CTRL 0x40080014, raise interrupt 10 (RAW 0x40F80400 bit 10, enable 0x40F80408) and read IRQVEC 0x40F80018: DEDVEC's value means row = interrupt number; repeat with row 11 (the stored vector expected) and with bits 3 and 4 both set */
static uint32_t vim_vector_load(TIK3VimState *s, unsigned n, bool load)
{
    uint32_t f = s->ecc_ctrl;

    if (!(f & (VIM_ECC_FORCE_SEC | VIM_ECC_FORCE_DED)) ||
        (!(f & VIM_ECC_FORCE_N_ROW) && s->ecc_row != n)) {
        return s->vec[n];
    }
    if (load && s->ecc_report) {
        /* logged by the aggregator: count, row, status and ESM event */
        s->ecc_report(s->ecc_report_opaque, n);
    }
    if (load && (f & VIM_ECC_ERROR_ONCE)) {
        s->ecc_ctrl &= ~(VIM_ECC_FORCE_SEC | VIM_ECC_FORCE_DED);
    }
    return (f & VIM_ECC_FORCE_DED) ? s->dedvec : s->vec[n];
}

static uint32_t vim_ack(TIK3VimState *s, bool fiq)
{
    uint32_t pri = vim_pri(s, fiq);
    uint32_t *act = fiq ? s->fiq_act : s->irq_act;
    uint32_t *depth = fiq ? &s->fiq_depth : &s->irq_depth;

    if (!(pri & VIM_VALID)) {
        return 0;
    }
    /* each nesting level has a strictly higher priority: at most 16 */
    assert(*depth < TI_K3_VIM_NUM_PRI);
    memmove(&act[1], &act[0], *depth * sizeof(act[0]));
    act[0] = pri;
    (*depth)++;
    vim_update(s);
    return vim_vector_load(s, pri & 0x3ff, true);
}

/* What a read of IRQVEC/FIQVEC returns, without acknowledging. */
static uint32_t vim_peek(TIK3VimState *s, bool fiq)
{
    uint32_t pri = vim_pri(s, fiq);

    return (pri & VIM_VALID) ? vim_vector_load(s, pri & 0x3ff, false) : 0;
}

static void vim_eoi(TIK3VimState *s, bool fiq)
{
    uint32_t *act = fiq ? s->fiq_act : s->irq_act;
    uint32_t *depth = fiq ? &s->fiq_depth : &s->irq_depth;

    if (*depth) {
        (*depth)--;
        memmove(&act[0], &act[1], *depth * sizeof(act[0]));
        act[*depth] = VIM_NONE;
    }
    vim_update(s);
}

static uint64_t vim_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3VimState *s = opaque;

    switch (addr) {
    case VIM_PID:
        return VIM_PID_VAL;
    case VIM_INFO:
        return TI_K3_VIM_NUM_IRQ;
    case VIM_PRIIRQ:
        return vim_pri(s, false);
    case VIM_PRIFIQ:
        return vim_pri(s, true);
    case VIM_IRQGSTS:
    case VIM_FIQGSTS: {
        uint32_t v = 0;

        for (int g = 0; g < TI_K3_VIM_NUM_GROUPS; g++) {
            uint32_t m = addr == VIM_FIQGSTS ? s->map[g] : ~s->map[g];

            v |= (vim_sts(s, g) & m) ? 1U << g : 0;
        }
        return v;
    }
    case VIM_IRQVEC:
        return vim_ack(s, false);
    case VIM_FIQVEC:
        return vim_ack(s, true);
    case VIM_ACTIRQ:
        return s->irq_depth ? s->irq_act[0] : 0;
    case VIM_ACTFIQ:
        return s->fiq_depth ? s->fiq_act[0] : 0;
    case VIM_DEDVEC:
        return s->dedvec;
    }
    if (addr >= VIM_GROUP_BASE && addr < VIM_GROUP_END) {
        int g = (addr - VIM_GROUP_BASE) / 0x20;

        switch ((addr - VIM_GROUP_BASE) & 0x1f) {
        case G_RAW:
            return s->raw[g];
        case G_STS:
            return vim_sts(s, g);
        case G_EN_SET:
        case G_EN_CLR:
            return s->en[g];
        case G_IRQSTS:
            return vim_sts(s, g) & ~s->map[g];
        case G_FIQSTS:
            return vim_sts(s, g) & s->map[g];
        case G_INTMAP:
            return s->map[g];
        case G_INTTYPE:
            return s->type[g];
        }
    }
    if (addr >= VIM_PRI_BASE && addr < VIM_PRI_BASE + 4 * TI_K3_VIM_NUM_IRQ) {
        return s->pri[(addr - VIM_PRI_BASE) / 4];
    }
    if (addr >= VIM_VEC_BASE && addr < VIM_VEC_BASE + 4 * TI_K3_VIM_NUM_IRQ) {
        return s->vec[(addr - VIM_VEC_BASE) / 4];
    }
    qemu_log_mask(LOG_GUEST_ERROR,
                  "ti-k3-vim: read of reserved offset 0x%" HWADDR_PRIx "\n",
                  addr);
    return 0;
}

static void vim_write(void *opaque, hwaddr addr, uint64_t val64,
                      unsigned size)
{
    TIK3VimState *s = opaque;
    uint32_t val = val64;

    switch (addr) {
    case VIM_PID:
    case VIM_INFO:
    case VIM_PRIIRQ:
    case VIM_PRIFIQ:
    case VIM_IRQGSTS:
    case VIM_FIQGSTS:
    case VIM_ACTIRQ:
    case VIM_ACTFIQ:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-vim: write to read-only offset 0x%" HWADDR_PRIx
                      "\n", addr);
        return;
    case VIM_IRQVEC:
        vim_eoi(s, false);
        return;
    case VIM_FIQVEC:
        vim_eoi(s, true);
        return;
    case VIM_DEDVEC:
        s->dedvec = val & ~3U;
        return;
    }
    if (addr >= VIM_GROUP_BASE && addr < VIM_GROUP_END) {
        int g = (addr - VIM_GROUP_BASE) / 0x20;

        switch ((addr - VIM_GROUP_BASE) & 0x1f) {
        case G_RAW:
            s->raw[g] |= val;
            break;
        case G_STS:
            vim_clear(s, g, val);
            break;
        case G_EN_SET:
            s->en[g] |= val;
            break;
        case G_EN_CLR:
            s->en[g] &= ~val;
            break;
        case G_IRQSTS:
            vim_clear(s, g, val & ~s->map[g]);
            break;
        case G_FIQSTS:
            vim_clear(s, g, val & s->map[g]);
            break;
        case G_INTMAP:
            s->map[g] = val;
            break;
        case G_INTTYPE:
            s->type[g] = val;
            break;
        }
        vim_update(s);
        return;
    }
    if (addr >= VIM_PRI_BASE && addr < VIM_PRI_BASE + 4 * TI_K3_VIM_NUM_IRQ) {
        s->pri[(addr - VIM_PRI_BASE) / 4] = val & 0xf;
        vim_update(s);
        return;
    }
    if (addr >= VIM_VEC_BASE && addr < VIM_VEC_BASE + 4 * TI_K3_VIM_NUM_IRQ) {
        s->vec[(addr - VIM_VEC_BASE) / 4] = val & ~3U;
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR,
                  "ti-k3-vim: write of 0x%x to reserved offset 0x%"
                  HWADDR_PRIx "\n", val, addr);
}

/*
 * A debugger's read (HMP x, the gdbstub: attrs.debug) of IRQVEC or FIQVEC
 * returns the vector without acknowledging it, so looking at the VIM
 * doesn't take a live interrupt away from the core.
 */
static MemTxResult vim_read_with_attrs(void *opaque, hwaddr addr,
                                       uint64_t *data, unsigned size,
                                       MemTxAttrs attrs)
{
    TIK3VimState *s = opaque;

    if (attrs.debug && (addr == VIM_IRQVEC || addr == VIM_FIQVEC)) {
        *data = vim_peek(s, addr == VIM_FIQVEC);
    } else {
        *data = vim_read(opaque, addr, size);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps vim_ops = {
    .read_with_attrs = vim_read_with_attrs,
    .write = vim_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
    .valid = { .min_access_size = 4, .max_access_size = 8 },
};

static void ti_k3_vim_reset_hold(Object *obj, ResetType type)
{
    TIK3VimState *s = TI_K3_VIM(obj);

    memset(s->raw, 0, sizeof(s->raw));
    memset(s->en, 0, sizeof(s->en));
    memset(s->map, 0, sizeof(s->map));
    memset(s->type, 0, sizeof(s->type));
    /* PRI_INT_j: field reset 0xf (Table of 6.3.3.20; its heading says 0) */
    /* HW-VERIFY(r5f): the VIM's PRI_INT_j registers reset to Fh (lowest priority) for all 512 interrupts; TI: TRM 6.3.3.20 (R5FSS_VIM PRI_INT_j): the field table gives reset Fh, the register heading 0h: the TRM disagrees with itself, the field table is followed; check: JTAG on a MAIN R5F core that no software has started yet (or MCU R5 core 0 halted at the R5 SPL's entry): read PRI_INT_0 at 0x0FF81000 (MAIN cores' view; 0x40F81000 on the MCU cores): 0x0000000F means the model is right */
    memset(s->pri, 0xf, sizeof(s->pri));
    memset(s->vec, 0, sizeof(s->vec));
    memset(s->irq_act, 0, sizeof(s->irq_act));
    memset(s->fiq_act, 0, sizeof(s->fiq_act));
    s->dedvec = 0;
    s->ecc_ctrl = 0;
    s->ecc_row = 0;
    s->irq_depth = 0;
    s->fiq_depth = 0;
    /* inputs keep their level; a high one is pending again */
    memcpy(s->raw, s->level, sizeof(s->raw));
}

static void ti_k3_vim_reset_exit(Object *obj, ResetType type)
{
    vim_update(TI_K3_VIM(obj));
}

static void ti_k3_vim_init(Object *obj)
{
    TIK3VimState *s = TI_K3_VIM(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &vim_ops, s, TYPE_TI_K3_VIM,
                          TI_K3_VIM_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    sysbus_init_irq(sbd, &s->fiq);
    qdev_init_gpio_in(DEVICE(obj), vim_set_input, TI_K3_VIM_NUM_IRQ);
}

static bool vim_post_load_check(void *opaque, int version_id, Error **errp)
{
    TIK3VimState *s = opaque;

    if (s->irq_depth > TI_K3_VIM_NUM_PRI || s->fiq_depth > TI_K3_VIM_NUM_PRI) {
        error_setg(errp, "ti-k3-vim: active depth out of range");
        return false;
    }
    return true;
}

static bool vim_ecc_needed(void *opaque)
{
    return ((TIK3VimState *)opaque)->ecc_ctrl != 0;
}

static const VMStateDescription vmstate_ti_k3_vim_ecc = {
    .name = TYPE_TI_K3_VIM "/ecc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = vim_ecc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ecc_ctrl, TIK3VimState),
        VMSTATE_UINT32(ecc_row, TIK3VimState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_vim = {
    .name = TYPE_TI_K3_VIM,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load_errp = vim_post_load_check,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(raw, TIK3VimState, TI_K3_VIM_NUM_GROUPS),
        VMSTATE_UINT32_ARRAY(en, TIK3VimState, TI_K3_VIM_NUM_GROUPS),
        VMSTATE_UINT32_ARRAY(map, TIK3VimState, TI_K3_VIM_NUM_GROUPS),
        VMSTATE_UINT32_ARRAY(type, TIK3VimState, TI_K3_VIM_NUM_GROUPS),
        VMSTATE_UINT32_ARRAY(level, TIK3VimState, TI_K3_VIM_NUM_GROUPS),
        VMSTATE_UINT8_ARRAY(pri, TIK3VimState, TI_K3_VIM_NUM_IRQ),
        VMSTATE_UINT32_ARRAY(vec, TIK3VimState, TI_K3_VIM_NUM_IRQ),
        VMSTATE_UINT32(dedvec, TIK3VimState),
        VMSTATE_UINT32_ARRAY(irq_act, TIK3VimState, TI_K3_VIM_NUM_PRI),
        VMSTATE_UINT32_ARRAY(fiq_act, TIK3VimState, TI_K3_VIM_NUM_PRI),
        VMSTATE_UINT32(irq_depth, TIK3VimState),
        VMSTATE_UINT32(fiq_depth, TIK3VimState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_vim_ecc,
        NULL
    },
};

/*
 * The VIC port: runs after each exception entry and return, with the BQL
 * held (arm_call_el_change_hook()). On an IRQ entry with SCTLR.VE set,
 * acknowledge and branch to the vector, as the core would with the VIC
 * port, in the state SCTLR.TE gives exception handlers.
 */
static void vim_vic_port(ARMCPU *cpu, void *opaque)
{
    TIK3VimState *s = opaque;
    CPUARMState *env = &cpu->env;

    if (CPU(cpu)->exception_index != EXCP_IRQ ||
        !(env->cp15.sctlr_el[1] & SCTLR_VE) ||
        !(vim_pri(s, false) & VIM_VALID)) {
        return;
    }
    /*
     * The exception entry has set the state from SCTLR.TE (Thumb with TE
     * set, ARM without); the vector is taken in that state.
     */
    env->regs[15] = vim_ack(s, false) & (env->thumb ? ~1U : ~0U);
}

static void ti_k3_vim_realize(DeviceState *dev, Error **errp)
{
    TIK3VimState *s = TI_K3_VIM(dev);

    if (s->cpu) {
        arm_register_el_change_hook(ARM_CPU(s->cpu), vim_vic_port, s);
    }
}

static const Property ti_k3_vim_properties[] = {
    DEFINE_PROP_LINK("cpu", TIK3VimState, cpu, TYPE_ARM_CPU, Object *),
};

static void ti_k3_vim_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->vmsd = &vmstate_ti_k3_vim;
    dc->realize = ti_k3_vim_realize;
    device_class_set_props(dc, ti_k3_vim_properties);
    rc->phases.hold = ti_k3_vim_reset_hold;
    rc->phases.exit = ti_k3_vim_reset_exit;
}

static const TypeInfo ti_k3_vim_types[] = {
    {
        .name = TYPE_TI_K3_VIM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3VimState),
        .instance_init = ti_k3_vim_init,
        .class_init = ti_k3_vim_class_init,
    },
};

DEFINE_TYPES(ti_k3_vim_types)
