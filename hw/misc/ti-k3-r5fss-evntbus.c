/*
 * TI K3 R5FSS COMMON0 EVNT_BUS_VBUSP_MMRS (event bus ECC counters), J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * From TI's J784S4 register sheet 231 (R5FSS0_COMMON0, region
 * EVNT_BUS_VBUSP_MMRS; R5FSS0/1/2 at 0x02A2D000/0x02A2E000/0x02A33000,
 * MCU_R5FSS0 at 0x4072F000; 256 bytes, TI appendix target firewalls) and
 * TRM SPRUJ52E 6.3.2.12 (Tables 6-25/6-26). Every
 * register with the sheet's reset and access:
 * - 0x00 DISABLE_CR: COMBINE_TCM_LOCKSTEP_MODE [0] R/W, "disables the CR
 *   logic to combine TCM in lockstep mode"; driven out on the named GPIO
 *   "combine-tcm-disable" (the SoC sizes core 0's TCMs from it).
 * - 0x04/0x08 CPU0/CPU1 SB_ERR_CNT_STATUS: EVNT_BUS0-8 2-bit counters
 *   [17:0] R; 0x0C/0x10 CPU0/CPU1 MB_ERR_CNT_STATUS: EVNT_BUS0-6 [13:0] R.
 *   Each event adds 1 to its counter, which stops at 3 (6.3.2.12).
 * - 0x14 ESM_STATUS [3:0] R: CPU0 SB, CPU0 MB, CPU1 SB, CPU1 MB; each
 *   interrupt is raised while any of its events' counters is nonzero
 *   (6.3.2.12), or set by ESM_SET.
 * - 0x18 ESM_SET [3:0] R/W1TS; 0x1C ESM_CLR R/W1TD: bits 8:0 decrement
 *   the CPU0 SB counters EB0-8, 15:9 CPU0 MB EB0-6, 24:16 CPU1 SB, 31:25
 *   CPU1 MB, by one per write (6.3.2.12). An interrupt set by ESM_SET
 *   is cleared by writing every R5FSS_EVNT_BUS_ESM_CLR bit that belongs
 *   to that interrupt (6.3.2.12; its example names bits [7-0] for bit 0, the sheet gives 8:0 for that
 *   interrupt's nine counters: the model clears it on a write having
 *   the group's first eight bits all set, all seven for the multi-bit
 *   groups 15:9 and 31:25; a reading).
 *   HW-VERIFY(r5f): an ESM_SET-set interrupt clears on one ESM_CLR write with the group's first eight bits (single-bit groups) or all seven (multi-bit groups) set; TI: TRM 6.3.2.12 "setting all the bits ... that correspond to that particular interrupt", example "bits [7-0]" against the workbook's 8:0; check: write 0x1 to 0x4072F018, write 0xFF to 0x4072F01C, read 0x4072F014 (expect 0), repeat with 0x1FF and with 0x7F
 * - 0x20 MASK_ESM_SET [3:0] R/W1TS "MASK", 0x24 MASK_ESM_CLR [3:0] R/W1TC
 *   "UNMASK": one mask, both read it; a masked interrupt is not driven to
 *   the ESM, ESM_STATUS shows it raw (a reading of "MASK the ... ESM
 *   events").
 * - 0x40 REVID R 0x60800103 (MODID 0x6080, REVMAJ 1, REVMIN 3).
 * Reads of ESM_CLR return 0 (a reading: W1TD has no read value given).
 * The event sources: the GPIO in "event" (lines: CPU0 SB EB0-8 0-8, MB
 * EB0-6 9-15, CPU1 SB 16-24, MB 25-31; a rising edge counts one). The
 * J784S4 SoC drives it from errors injected through the cores' ECC
 * aggregators (RAM IDs 0-26), gated by the core's PMCR.X and TCM ECC
 * check enables (hw/arm/ti-j784s4.c j784s4_r5_ecc_inject()); QEMU makes
 * no soft errors of its own. Said once under -d unimp. Outputs: the four
 * ESM level events of the TI appendix (ECC_SE/DE_TO_ESM_0/1). The 3-cycle
 * decrement latency is not modelled.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-r5fss-evntbus.h"

#define EB_DISABLE_CR       0x00
#define EB_CNT_STATUS0      0x04    /* 0x04..0x10 */
#define EB_ESM_STATUS       0x14
#define EB_ESM_SET          0x18
#define EB_ESM_CLR          0x1c
#define EB_MASK_SET         0x20
#define EB_MASK_CLR         0x24
#define EB_REVID            0x40
#define EB_REVID_VALUE      0x60800103U

/* Interrupt i's counters: first index into cnt[], count, ESM_CLR shift */
static const struct { int first, n, shift; } eb_grp[4] = {
    { 0, 9, 0 }, { 9, 7, 9 }, { 16, 9, 16 }, { 25, 7, 25 },
};

static uint32_t eb_status(TIK3R5fssEvntBusState *s)
{
    uint32_t st = s->esm_set;

    for (int i = 0; i < 4; i++) {
        for (int k = 0; k < eb_grp[i].n; k++) {
            if (s->cnt[eb_grp[i].first + k]) {
                st |= BIT(i);
            }
        }
    }
    return st;
}

static void eb_update(TIK3R5fssEvntBusState *s)
{
    /* HW-VERIFY(r5f): an EVNT_BUS interrupt masked through MASK_ESM_SET is not driven to the ESM while ESM_STATUS still shows it (raw), and MASK_ESM_SET and MASK_ESM_CLR both read the one mask; TI: workbook sheet 231 describes the bits only as "MASK CPU0 single bit error ESM event" (R/W1TS) and "UNMASK ..." (R/W1TC); whether ESM_STATUS is masked too is not stated (a reading, shared by the independent case evb/esm-mask); check: from Linux on the EVM: `devmem2 0x4072F020 w 1` (MASK_ESM_SET), `devmem2 0x4072F018 w 1` (ESM_SET), then `devmem2 0x4072F014 w` (ESM_STATUS: 1 if raw) and MCU_ESM0's raw status of event 50 `devmem2 0x40800420 w` (bit 18: 0 if masked); clean up with `devmem2 0x4072F01C w 0x1FF` and `devmem2 0x4072F024 w 1`; ESM_STATUS 1 with the ESM bit 0 means the model is right */
    uint32_t st = eb_status(s) & ~s->mask;

    for (int i = 0; i < 4; i++) {
        qemu_set_irq(s->irq[i], (st >> i) & 1);
    }
}

/* Register 0x04 + 4 * r (r = CPU0 SB, CPU1 SB, CPU0 MB, CPU1 MB) */
static uint32_t eb_cnt_reg(TIK3R5fssEvntBusState *s, int r)
{
    int g = (r & 1) * 2 + (r >> 1);     /* eb_grp index */
    uint32_t v = 0;

    for (int k = 0; k < eb_grp[g].n; k++) {
        v |= (uint32_t)s->cnt[eb_grp[g].first + k] << (2 * k);
    }
    return v;
}

static void eb_log_once(TIK3R5fssEvntBusState *s)
{
    if (!s->logged) {
        s->logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: R5F event bus ECC events come only "
                      "from ECC aggregator injections (QEMU makes no soft "
                      "errors), counted at the injection; ESM_CLR's 3-cycle "
                      "latency is not modelled\n",
                      object_get_canonical_path_component(OBJECT(s)));
    }
}

static uint64_t eb_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3R5fssEvntBusState *s = opaque;

    eb_log_once(s);
    switch (addr) {
    case EB_DISABLE_CR:
        return s->disable_cr;
    case EB_CNT_STATUS0 ... EB_CNT_STATUS0 + 0xc:
        return eb_cnt_reg(s, (addr - EB_CNT_STATUS0) / 4);
    case EB_ESM_STATUS:
    case EB_ESM_SET:
        return eb_status(s);
    case EB_MASK_SET:
    case EB_MASK_CLR:
        return s->mask;
    case EB_REVID:
        return EB_REVID_VALUE;
    /* HW-VERIFY(r5f): a read of EVNT_BUS ESM_CLR (offset 1Ch) returns 0; TI: workbook sheet 231 gives ESM_CLR as R/W1TD (write 1 to decrement) with reset 0 and no read meaning (a reading); check: from Linux on the EVM: `devmem2 0x4072F01C w` with no ECC event pending: 0 means the model is right; after `devmem2 0x4072F018 w 1` read it again to see whether it mirrors the status instead */
    case EB_ESM_CLR:
    default:
        return 0;
    }
}

static void eb_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3R5fssEvntBusState *s = opaque;

    eb_log_once(s);
    switch (addr) {
    case EB_DISABLE_CR:
        s->disable_cr = val & 1;
        qemu_set_irq(s->combine_dis, s->disable_cr);
        return;
    case EB_ESM_SET:
        s->esm_set |= val & 0xf;
        break;
    case EB_ESM_CLR:
        for (int i = 0; i < 4; i++) {
            /*
             * "setting all the bits ... that correspond to that particular
             * interrupt": the group's bits, seven for the multi-bit
             * interrupts (15:9, 31:25); for the nine-bit groups the TRM's
             * example ("bits [7-0]") is enough.
             */
            uint32_t eight = MAKE_64BIT_MASK(eb_grp[i].shift,
                                             MIN(eb_grp[i].n, 8));

            for (int k = 0; k < eb_grp[i].n; k++) {
                uint8_t *c = &s->cnt[eb_grp[i].first + k];

                if ((val >> (eb_grp[i].shift + k)) & 1 && *c) {
                    (*c)--;
                }
            }
            /* HW-VERIFY(r5f): an interrupt set through EVNT_BUS ESM_SET is cleared by a write to ESM_CLR with the first eight bits of its group set (bits 7:0 for CPU0 single-bit), although the group has nine counters (bits 8:0); TI: TRM 6.3.2.12: it clears when all the R5FSS_EVNT_BUS_ESM_CLR bits of that interrupt are written as 1, its example naming bits [7-0]; workbook sheet 231 gives bits 8:0 for the nine CPU0 single-bit counters: the two disagree (the independent case evb/esm-set-clear writes the sheet's full masks); check: from Linux on the EVM (MCU_R5FSS0 EVNT_BUS at 0x4072F000; clear it again afterwards, MCU_ESM0 event 50 fires meanwhile): `devmem2 0x4072F018 w 1` (ESM_SET), `devmem2 0x4072F014 w` reads 1, `devmem2 0x4072F01C w 0xFF`, read ESM_STATUS again: 0 means eight bits are enough (model right); still 1 until `devmem2 0x4072F01C w 0x1FF` means the sheet's nine */
            if ((val & eight) == eight) {
                s->esm_set &= ~BIT(i);
            }
        }
        break;
    case EB_MASK_SET:
        s->mask |= val & 0xf;
        break;
    case EB_MASK_CLR:
        s->mask &= ~(val & 0xf);
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%" PRIx64 " to read-only "
                      "or reserved offset 0x%02" HWADDR_PRIx "\n",
                      object_get_canonical_path_component(OBJECT(s)),
                      val, addr);
        return;
    }
    eb_update(s);
}

static const MemoryRegionOps eb_ops = {
    .read = eb_read,
    .write = eb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/* An event: the counter goes up by one on a rising edge, up to 3 */
static void eb_event(void *opaque, int n, int level)
{
    TIK3R5fssEvntBusState *s = opaque;

    if (level && n < TI_K3_R5FSS_EVNTBUS_EVENTS && s->cnt[n] < 3) {
        s->cnt[n]++;
        eb_update(s);
    }
}

static void eb_reset_hold(Object *obj, ResetType type)
{
    TIK3R5fssEvntBusState *s = TI_K3_R5FSS_EVNTBUS(obj);

    s->disable_cr = 0;
    memset(s->cnt, 0, sizeof(s->cnt));
    s->esm_set = 0;
    s->mask = 0;
    eb_update(s);
    qemu_set_irq(s->combine_dis, 0);
}

static void eb_init(Object *obj)
{
    TIK3R5fssEvntBusState *s = TI_K3_R5FSS_EVNTBUS(obj);

    memory_region_init_io(&s->iomem, obj, &eb_ops, s, "ti-k3-r5fss-evntbus",
                          TI_K3_R5FSS_EVNTBUS_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int i = 0; i < TI_K3_R5FSS_EVNTBUS_IRQ_NUM; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[i]);
    }
    qdev_init_gpio_in_named(DEVICE(obj), eb_event, "event",
                            TI_K3_R5FSS_EVNTBUS_EVENTS);
    qdev_init_gpio_out_named(DEVICE(obj), &s->combine_dis,
                             TI_K3_R5FSS_EVNTBUS_COMBINE_DIS, 1);
}

static const VMStateDescription vmstate_eb = {
    .name = TYPE_TI_K3_R5FSS_EVNTBUS,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(disable_cr, TIK3R5fssEvntBusState),
        VMSTATE_UINT8_ARRAY(cnt, TIK3R5fssEvntBusState,
                            TI_K3_R5FSS_EVNTBUS_EVENTS),
        VMSTATE_UINT32(esm_set, TIK3R5fssEvntBusState),
        VMSTATE_UINT32(mask, TIK3R5fssEvntBusState),
        VMSTATE_END_OF_LIST()
    },
};

static void eb_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = eb_reset_hold;
    dc->vmsd = &vmstate_eb;
    dc->desc = "TI K3 R5FSS event bus ECC counters (COMMON0 EVNT_BUS)";
}

static const TypeInfo eb_info = {
    .name = TYPE_TI_K3_R5FSS_EVNTBUS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3R5fssEvntBusState),
    .instance_init = eb_init,
    .class_init = eb_class_init,
};

static void eb_register_types(void)
{
    type_register_static(&eb_info);
}

type_init(eb_register_types)
