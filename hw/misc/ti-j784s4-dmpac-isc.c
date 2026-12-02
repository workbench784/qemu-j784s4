/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 DMPAC0 SL2 DMSC-side initiator-side security controls
 *
 * The ISCs of DMPAC0's SL2 master ports SDE, DOF_RD, DOF, FOCO_0 and
 * FOCO_1 (DMPAC_SL2_DMSC_ISC, 0x45859000, 0x400 each). Registers: TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 84_DMPAC0,
 * region DMPAC_SL2_DMSC_ISC, generated into ti-j784s4-dmpac-isc.c.inc by
 * scripts/ti-j784s4-dmpac-isc-gen.py (5 endpoints, 30 registers; the
 * script checks the layout, field access types, reset source and resets
 * assumed here). Behaviour: TRM SPRUJ52E 3.2.3.1 and Figure 3-3.
 *
 * Per endpoint: REGION_0 CONTROL +0x0 (NOPRIV 27:26, PRIV 25:24, PASS 21,
 * NONSEC 20, SEC 19:16, PRIV_ID 15:8 reset = the port's Priv-ID D0h-D4h,
 * DEF 6 R 0, CH_MODE 5, LOCK 4 R/W1TS, ENABLE 3:0), START_ADDRESS_L +0x10
 * (R/W), START_ADDRESS_H +0x14 (15:0), END_ADDRESS_L +0x18 (31:12 R/W,
 * 11:0 R FFFh), END_ADDRESS_H +0x1C (15:0); DEF_CONTROL +0x20 (as CONTROL,
 * DEF 1, CH_MODE 0 and ENABLE Ah read-only). Reset: every field's source
 * is main_srst_mod_g_rst_n, so a MAIN-domain reset (the machine calls
 * device_cold_reset() from its MAIN reset, the block sitting in the
 * DMSC's MCU-side window) and a system reset take the registers back.
 *
 * Modelled: the registers with TI's access (reserved bits read 0, read-
 * only fields fixed, other words of the 1 KB window read 0 and drop
 * writes, -d guest_errors), LOCK: once set (only a reset clears it) the
 * region's registers keep their values (REGION_0: CONTROL, START and END;
 * DEF_CONTROL its own), writes ignored and logged under -d guest_errors.
 * Not modelled: the attribute rewrite itself (Priv-ID, secure and priv
 * bits of the SL2 masters' transactions): no DMPAC SL2 master runs from
 * software in the model (the FOCOs' HTS start is not wired, DOF and SDE
 * move no data), and nothing reads a Priv-ID on DMPAC SL2; logged under
 * -d unimp once per endpoint on the first changing write. Access: the
 * firewall view in front of 0x45800000 (TIFS only on silicon) is the
 * firewall model's, not checked here.
 *
 * HW-VERIFY(dmpac): LOCK on REGION_0 CONTROL also freezes that region's START_ADDRESS and END_ADDRESS registers, and DEF_CONTROL's LOCK only DEF_CONTROL; TI: workbook sheet 84: LOCK locks the region, its values then fixed, TRM 3.2.3.1 Figure 3-3: L is the config lock; check: from TIFS (JTAG with the 0x45800000 firewall open) write 0x10 to 0x45859000, then 0x12345000 to 0x45859010 and read it back (0: frozen)
 * HW-VERIFY(dmpac): a MAIN-domain reset (SW_MAIN_POR, SW_MAIN_WARMRST, PORz) takes DMPAC_SL2_DMSC_ISC back to its resets, while DMPAC0's own LPSC module reset (MAIN PSC0 LPSC 103) leaves it; TI: sheet 84 gives every field the reset source main_srst_mod_g_rst_n (not DMPAC's module reset), the block lies in the DMSC's configuration space (0x458xxxxx) next to the CBASS ISCs; check: from TIFS write 0x00001000 to 0x45859010, SyncReset then Enable LPSC 103, read it (0x1000 expected), then SW_MAIN_WARMRST (0x43018174 = 0x00060000 with WKUP partition 6 unlocked) and read it again (0 expected)
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-dmpac-isc.h"

#include "ti-j784s4-dmpac-isc.c.inc"
QEMU_BUILD_BUG_ON(ARRAY_SIZE(ti_j784s4_dmpac_isc_endpoints) !=
                  TI_J784S4_DMPAC_ISC_EPS);

#define W_CONTROL       0
#define W_START_L       4
#define W_START_H       5
#define W_END_L         6
#define W_END_H         7
#define W_DEF           8
#define CTL_LOCK        (1u << 4)
#define CTL_RW          0x0f3fff2fu     /* CONTROL's R/W fields */
#define DEF_RW          0x0f3fff00u     /* DEF_CONTROL's */
#define DEF_FIXED       0x4au           /* DEF 1, ENABLE Ah */

static const uint32_t isc_wmask[TI_J784S4_DMPAC_ISC_WORDS] = {
    [W_CONTROL] = CTL_RW, [W_START_L] = 0xffffffff, [W_START_H] = 0xffff,
    [W_END_L] = 0xfffff000, [W_END_H] = 0xffff, [W_DEF] = DEF_RW,
};

static bool isc_word(hwaddr off, int *w)
{
    if ((off & 3) || off > 0x20 || (off >= 0x4 && off <= 0xc)) {
        return false;
    }
    *w = off / 4;
    return true;
}

static uint64_t isc_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DmpacIscPort *p = opaque;
    int w;

    if (!isc_word(off, &w)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-isc: %s: read of "
                      "reserved offset 0x%" HWADDR_PRIx "\n",
                      ti_j784s4_dmpac_isc_endpoints[p->ep].name, off);
        return 0;
    }
    return p->s->regs[p->ep][w];
}

static void isc_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4DmpacIscPort *p = opaque;
    uint32_t *r = p->s->regs[p->ep];
    const char *name = ti_j784s4_dmpac_isc_endpoints[p->ep].name;
    uint32_t lock, nv;
    int w;

    if (!isc_word(off, &w)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-isc: %s: write of "
                      "reserved offset 0x%" HWADDR_PRIx ", ignored\n",
                      name, off);
        return;
    }
    lock = (w == W_DEF ? r[W_DEF] : r[W_CONTROL]) & CTL_LOCK;
    if (lock) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-isc: %s: write of "
                      "0x%" PRIx64 " at 0x%" HWADDR_PRIx " to a locked "
                      "region, ignored\n", name, val, off);
        return;
    }
    nv = (r[w] & ~isc_wmask[w]) | (val & isc_wmask[w]);
    if (w == W_CONTROL || w == W_DEF) {
        nv |= val & CTL_LOCK;                   /* R/W1TS */
    }
    if (nv != r[w] && !p->s->logged[p->ep]) {
        p->s->logged[p->ep] = true;
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-dmpac-isc: %s: configured; "
                      "the SL2 port's Priv-ID, secure and priv attributes "
                      "are not rewritten (no DMPAC SL2 master runs in the "
                      "model)\n", name);
    }
    r[w] = nv;
}

static const MemoryRegionOps isc_ops = {
    .read = isc_read,
    .write = isc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void isc_reset(DeviceState *dev)
{
    TIJ784S4DmpacIsc *s = TI_J784S4_DMPAC_ISC(dev);

    memset(s->regs, 0, sizeof(s->regs));
    for (int e = 0; e < TI_J784S4_DMPAC_ISC_EPS; e++) {
        uint32_t id = ti_j784s4_dmpac_isc_endpoints[e].privid << 8;

        s->regs[e][W_CONTROL] = id;
        s->regs[e][W_END_L] = 0xfff;
        s->regs[e][W_DEF] = id | DEF_FIXED;
    }
}

static void isc_init(Object *obj)
{
    TIJ784S4DmpacIsc *s = TI_J784S4_DMPAC_ISC(obj);

    for (int e = 0; e < TI_J784S4_DMPAC_ISC_EPS; e++) {
        s->port[e].s = s;
        s->port[e].ep = e;
        memory_region_init_io(&s->iomem[e], obj, &isc_ops, &s->port[e],
                              ti_j784s4_dmpac_isc_endpoints[e].name,
                              TI_J784S4_DMPAC_ISC_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[e]);
    }
}

static const VMStateDescription vmstate_isc = {
    .name = TYPE_TI_J784S4_DMPAC_ISC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(regs, TIJ784S4DmpacIsc,
                               TI_J784S4_DMPAC_ISC_EPS,
                               TI_J784S4_DMPAC_ISC_WORDS),
        VMSTATE_END_OF_LIST()
    },
};

static void isc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_isc;
    device_class_set_legacy_reset(dc, isc_reset);
}

static const TypeInfo isc_info = {
    .name = TYPE_TI_J784S4_DMPAC_ISC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4DmpacIsc),
    .instance_init = isc_init,
    .class_init = isc_class_init,
};

static void isc_register_types(void)
{
    type_register_static(&isc_info);
}

type_init(isc_register_types)
