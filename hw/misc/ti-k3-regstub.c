/*
 * TI K3 table-driven register stub (FSS, OSPI wrapper, SDHCI tail)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What this is
 * ------------
 * A well-made stub in the sense of the deadline review's 08:11 rule: every
 * register of a TI register-workbook region with TI's reset value and its
 * per-field access (hw/misc/ti-k3-regstub-tables.c.inc, generated from
 * J784S4_Registers_Public_20250808: sheets 118 MCU_FSS0, 119 FSAS (genregs
 * and OTFA), 120 HYPERBUS1P0 (syscfg, core), 121/122 OSPI_0/1 ospi_cfg,
 * 159/160 MMCSD1/0 mmc_ctlcfg 0x60-0xfb and 0x100-0xfff). Writes are stored
 * as the access says (R/W stored, R/W1TS sets, R/W1TC clears, W not stored
 * and reads 0, R keeps its reset); the first write to each register logs
 * one line under -d unimp ("stored only": its function is not modelled);
 * an offset no register has reads 0 and is logged as a guest error.
 * Accesses of 1, 2 and 4 bytes act on the bytes they cover (the SDHCI tail
 * has 8- and 16-bit registers).
 *
 * Polled bits answering as the hardware would (inferred from the register
 * descriptions, not measured on a board):
 * - TI's interrupt quartet <p>IRQ_STATUS_RAW / <p>IRQ_STATUS /
 *   <p>IRQ_ENABLE_SET / <p>IRQ_ENABLE_CLR (tables fss, fsas; no J784S4
 *   instance uses them since ti-k3-fss models both blocks): the enable is one
 *   value that both SET and CLR read; STATUS reads RAW & enable and its
 *   W1TC clears RAW. No interrupt line is driven (nothing raises one).
 * - Status bits that come up a short virtual time after the module's
 *   reset (regstub_init_bits[]): OSPI_CFG_STAT MEM_INIT_DONE, the HyperBus
 *   subsystem's RAM_STAT INIT_DONE and DLL_STAT MDLL_LOCK / SDL_LOCK.
 * - CQHCI CQ_CAPABILITIES ITCFMUL/ITCFVAL: set by the SS model from its
 *   CTL_CFG_1 CQFMUL/CQFVAL (ti_k3_regstub_set_bits(), link "cqhci" of
 *   ti-k3-sdhci-phy).
 * - UHS-II (not supported by MMCSD0/1): UHS2_SOFTWARE_RESET's two resets
 *   clear themselves at once, FORCE_UHSII_ERR_INT_STS sets the bits it is
 *   written with in UHS2_ERR_INTR_STS (regstub_named() below; that
 *   register is in the stub linked as "uhs2-err" when it is not here).
 * - CQHCI (sheet 160 CQ_CONTROL bit 8 CLEAR_ALL_TASKS, CQ_TASK_CLEAR): with
 *   no command queue engine there is never a task, so a clear completes at
 *   once and reads 0. HALT (bit 0) reads back as written: halted at once.
 *
 * Not modelled: everything else these registers control (OTFA encryption
 * and MAC, the HyperBus subsystem's MDLL_CODE (the HyperBus controller,
 * hyperbus_core, is ti-k3-hbmc's), the OSPI wrapper's ECC/IRQ, the SDHCI
 * 4.10 presets, ADMA3, a UHS-II link (the device has none), the CQHCI
 * engine, boot timeout).
 */

#include "qemu/osdep.h"
#include "qemu/bitmap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-regstub.h"
#include "migration/vmstate.h"

#include "ti-k3-regstub-tables.c.inc"

static int regstub_find(TIK3RegStubState *s, uint32_t word)
{
    for (unsigned i = 0; i < s->nregs; i++) {
        if (s->table->regs[i].off == word) {
            return i;
        }
    }
    return -1;
}

void ti_k3_regstub_set_bits(TIK3RegStubState *s, uint32_t off, uint32_t mask,
                            uint32_t val)
{
    int i = s->table ? regstub_find(s, off) : -1;

    if (i >= 0) {
        s->val[i] = (s->val[i] & ~mask) | (val & mask);
    }
}

static bool name_ends(const TIK3StubReg *r, const char *suffix)
{
    return g_str_has_suffix(r->name, suffix);
}

/* the register of the same prefix as @r with @from replaced by @to */
static int regstub_partner(TIK3RegStubState *s, int i, const char *from,
                           const char *to)
{
    const char *n = s->table->regs[i].name;
    size_t pl = strlen(n) - strlen(from);
    g_autofree char *want = g_strdup_printf("%.*s%s", (int)pl, n, to);

    for (unsigned j = 0; j < s->nregs; j++) {
        if (!strcmp(s->table->regs[j].name, want)) {
            return j;
        }
    }
    return -1;
}

/*
 * The SDHCI's UHS-II registers (sheets 159/160, mmc_ctlcfg 0x80-0x120).
 * UHS-II is not supported by MMCSD0/1 (TRM 12.3.6.1.2; CAPABILITIES
 * UHS2_SUPPORT 0), so nothing stands behind them but what the sheet says
 * of the registers themselves: UHS2_SOFTWARE_RESET HOST_FULL_RESET (bit 0)
 * and HOST_SDTRAN_RESET (bit 1) clear themselves when their reset
 * completes, and a write of 1 to a FORCE_UHSII_ERR_INT_STS bit sets that
 * bit of UHS2_ERR_INTR_STS (the force register is not physically
 * implemented and reads 0).
 * HW-VERIFY(mmc): with no UHS-II interface the two software resets complete at once and reset nothing visible (the bits read 0 right after the write; the SD host's own registers keep their values); TI: sheet 160 UHS2_SOFTWARE_RESET "cleared automatically at completion", silent on its time and on its effect without UHS-II; check: on a board write 0x04F800C0 = 3 and read it back at once, then read 0x04F80028 (HOST_CONTROL1) for a change.
 * HW-VERIFY(mmc): a forced UHS-II error sets UHS2_ERR_INTR_STS whatever UHS2_ERR_INTR_STS_ENA holds, and raises no interrupt (no UHS-II error reaches the SD host's ERROR_INT_STAT); TI: sheet 160 FORCE_UHSII_ERR_INT_STS makes the host controller set the matching UHS-II Error Interrupt Status bits, silent on the enable and the interrupt; check: on a board with 0x04F800C8 = 0 write 0x04F80120 = 1, read 0x04F800C4 and 0x04F80030.
 */
#define UHS2_SW_RESETS      0x3u

/* the table index of the register named @name, -1 if the table has none */
static int regstub_named(TIK3RegStubState *s, const char *name)
{
    for (unsigned j = 0; j < s->nregs; j++) {
        if (!strcmp(s->table->regs[j].name, name)) {
            return j;
        }
    }
    return -1;
}

static uint32_t regstub_read_word(TIK3RegStubState *s, int i)
{
    const TIK3StubReg *r = &s->table->regs[i];
    int p;

    if (name_ends(r, "IRQ_ENABLE_CLR") &&
        (p = regstub_partner(s, i, "CLR", "SET")) >= 0) {
        return s->val[p];
    }
    if (name_ends(r, "IRQ_STATUS")) {
        int raw = regstub_partner(s, i, "STATUS", "STATUS_RAW");
        int en = regstub_partner(s, i, "STATUS", "ENABLE_SET");
        if (raw >= 0 && en >= 0) {
            return s->val[raw] & s->val[en];
        }
    }
    return s->val[i];
}

static void regstub_write_word(TIK3RegStubState *s, int i, uint32_t v,
                               uint32_t bmask)
{
    const TIK3StubReg *r = &s->table->regs[i];
    uint32_t *store = &s->val[i];
    int p;

    if (name_ends(r, "IRQ_ENABLE_CLR") &&
        (p = regstub_partner(s, i, "CLR", "SET")) >= 0) {
        store = &s->val[p];
    } else if (name_ends(r, "IRQ_STATUS") &&
               (p = regstub_partner(s, i, "STATUS", "STATUS_RAW")) >= 0) {
        store = &s->val[p];
    }
    *store = (*store & ~(r->rw & bmask)) | (v & r->rw & bmask);
    *store &= ~(v & r->w1tc & bmask);
    *store |= v & r->w1ts & bmask;
    if (name_ends(r, "CQ_CONTROL")) {
        *store &= ~BIT(8);              /* CLEAR_ALL_TASKS: no tasks */
    } else if (name_ends(r, "CQ_TASK_CLEAR")) {
        *store = 0;
    } else if (name_ends(r, "UHS2_SOFTWARE_RESET")) {
        *store &= ~UHS2_SW_RESETS;      /* the resets complete at once */
    } else if (name_ends(r, "FORCE_UHSII_ERR_INT_STS")) {
        TIK3RegStubState *e = s->uhs2_err ? s->uhs2_err : s;

        p = regstub_named(e, "MMC_CTLCFG_UHS2_ERR_INTR_STS");
        if (p >= 0) {
            e->val[p] |= v & r->wo & bmask;
        }
    }
    if (!test_and_set_bit(i, s->logged)) {
        qemu_log_mask(LOG_UNIMP, "%s: %s (0x%03x) <- 0x%08x: stored only\n",
                      object_get_canonical_path_component(OBJECT(s)),
                      r->name, r->off, v);
    }
}

static uint64_t regstub_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3RegStubState *s = opaque;
    uint32_t a = s->window_offset + addr;
    unsigned sh = (a & 3) * 8;
    int i = regstub_find(s, a & ~3);

    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%x\n",
                      object_get_canonical_path_component(OBJECT(s)), a);
        return 0;
    }
    return extract64(regstub_read_word(s, i), sh, size * 8);
}

static void regstub_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    TIK3RegStubState *s = opaque;
    uint32_t a = s->window_offset + addr;
    unsigned sh = (a & 3) * 8;
    int i = regstub_find(s, a & ~3);

    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: write 0x%" PRIx64 " to reserved offset 0x%x\n",
                      object_get_canonical_path_component(OBJECT(s)), val, a);
        return;
    }
    regstub_write_word(s, i, val << sh, MAKE_64BIT_MASK(sh, size * 8));
}

static const MemoryRegionOps regstub_ops = {
    .read = regstub_read,
    .write = regstub_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.unaligned = false,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/*
 * Status bits that come up a short virtual time after the module's reset
 * (every bit reads 0 at reset on its sheet):
 * - OSPI_CFG_STAT[1] MEM_INIT_DONE (sheets 121/122: 0 while the memory
 *   initialises, 1 once it is done).
 * - HYPERBUS_SYSCFG_RAM_STAT_REG[0] INIT_DONE (sheet 120: set once the
 *   FIFO RAMs have initialised themselves, and software waits for it
 *   before starting transfers; TRM 12.3.3.4.1.1 Table 12-222 step 1).
 * - HYPERBUS_SYSCFG_DLL_STAT_REG[0] MDLL_LOCK and [1] SDL_LOCK (sheet 120;
 *   Table 12-222 step 2: the MDLL locks when the module's reset is
 *   released with its clocks stable, which the model's clocks always are).
 *   MDLL_CODE (10:2) stays 0.
 * HW-VERIFY(mmc): OSPI_CFG_STAT MEM_INIT_DONE becomes 1 10 us after the module's reset; TI: sheets 121/122 give the bit and its reset value 0, no time (the model's 256-location SRAM at the 166 MHz interface clock would take about 2 us at one location per clock); check: on a board read 0x47044008 right after LPSC_mcu_ospi_0 (WKUP PSC0 LPSC 10) is enabled: bit 1 set means the initialisation is over by then
 * HW-VERIFY(mmc): HyperBus RAM_STAT INIT_DONE becomes 1 10 us after the HyperBus module's reset is asserted (machine reset, or WKUP PSC0 LPSC 12 moved into SwRstDisable or SyncReset), also while the LPSC still holds the module in reset; TI: sheet 120 and TRM 12.3.3.4.1.1 Table 12-222 step 1 give the bit and that software polls it, no time; check: on an EVM put WKUP PSC0 LPSC 12 (MDCTL 0x42000a30) to SwRstDisable and back to Enable (PTCMD 0x42000120), then read 0x47030008 at once: 1 means the FIFO RAM initialisation is over by then
 * HW-VERIFY(mmc): HyperBus DLL_STAT MDLL_LOCK and SDL_LOCK become 1 10 us after the module's reset is asserted (as INIT_DONE; on silicon the MDLL locks after the reset is released), also with no HyperBus memory on the pins, and MDLL_CODE reads 0; TI: sheet 120 and Table 12-222 step 2 (release the HyperBus module's reset once all its clocks are stable; MDLL_LOCK and SDL_LOCK show whether the master and slave delay lines have locked), no time, no code value; check: on an EVM (no HyperBus device) enable WKUP PSC0 LPSC 12 and read 0x47030004: bits 1:0 set, bits 10:2 give the real MDLL code
 */
#define REGSTUB_INIT_NS 10000

static const struct {
    const char *reg;
    uint32_t bits;
} regstub_init_bits[] = {
    { "OSPI_CFG_STAT", BIT(1) },
    { "HYPERBUS_SYSCFG_RAM_STAT_REG", BIT(0) },
    { "HYPERBUS_SYSCFG_DLL_STAT_REG", BIT(1) | BIT(0) },
};

static void regstub_init_done(void *opaque)
{
    TIK3RegStubState *s = opaque;

    for (unsigned k = 0; k < s->n_init; k++) {
        s->val[s->init_reg[k]] |= s->init_bits[k];
    }
}

static void regstub_reset_hold(Object *obj, ResetType type)
{
    TIK3RegStubState *s = TI_K3_REGSTUB(obj);

    for (unsigned i = 0; i < s->nregs; i++) {
        s->val[i] = s->table->regs[i].reset;
    }
    if (s->init_timer) {
        timer_mod(s->init_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  REGSTUB_INIT_NS);
    }
}

static void regstub_realize(DeviceState *dev, Error **errp)
{
    TIK3RegStubState *s = TI_K3_REGSTUB(dev);

    for (unsigned i = 0; i < ARRAY_SIZE(ti_k3_regstub_tables); i++) {
        if (s->table_name &&
            !strcmp(s->table_name, ti_k3_regstub_tables[i].name)) {
            s->table = &ti_k3_regstub_tables[i];
        }
    }
    if (!s->table || !s->size) {
        error_setg(errp, "ti-k3-regstub: unknown table '%s' or no size",
                   s->table_name ? s->table_name : "");
        return;
    }
    s->nregs = s->table->n;
    s->val = g_new0(uint32_t, s->nregs);
    s->logged = bitmap_new(s->nregs);
    for (unsigned i = 0; i < s->nregs; i++) {
        for (unsigned k = 0; k < ARRAY_SIZE(regstub_init_bits); k++) {
            if (!strcmp(s->table->regs[i].name, regstub_init_bits[k].reg)) {
                assert(s->n_init < ARRAY_SIZE(s->init_reg));
                s->init_reg[s->n_init] = i;
                s->init_bits[s->n_init++] = regstub_init_bits[k].bits;
            }
        }
    }
    if (s->n_init) {
        s->init_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, regstub_init_done, s);
    }
    memory_region_init_io(&s->mmio, OBJECT(s), &regstub_ops, s,
                          TYPE_TI_K3_REGSTUB, s->size);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static bool regstub_init_timer_needed(void *opaque)
{
    TIK3RegStubState *s = opaque;

    return s->init_timer && timer_pending(s->init_timer);
}

static const VMStateDescription vmstate_regstub_init_timer = {
    .name = TYPE_TI_K3_REGSTUB "/init-timer",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = regstub_init_timer_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(init_timer, TIK3RegStubState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_regstub = {
    .name = TYPE_TI_K3_REGSTUB,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32_ALLOC(val, TIK3RegStubState, nregs, 0,
                                    vmstate_info_uint32, uint32_t),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_regstub_init_timer,
        NULL
    },
};

static const Property regstub_props[] = {
    DEFINE_PROP_STRING("table", TIK3RegStubState, table_name),
    DEFINE_PROP_UINT32("window-offset", TIK3RegStubState, window_offset, 0),
    DEFINE_PROP_UINT32("size", TIK3RegStubState, size, 0),
    DEFINE_PROP_LINK("uhs2-err", TIK3RegStubState, uhs2_err,
                     TYPE_TI_K3_REGSTUB, TIK3RegStubState *),
};

static void regstub_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = regstub_realize;
    dc->vmsd = &vmstate_regstub;
    rc->phases.hold = regstub_reset_hold;
    device_class_set_props(dc, regstub_props);
}

static const TypeInfo regstub_info = {
    .name = TYPE_TI_K3_REGSTUB,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3RegStubState),
    .class_init = regstub_class_init,
};

static void regstub_register(void)
{
    type_register_static(&regstub_info);
}
type_init(regstub_register)
