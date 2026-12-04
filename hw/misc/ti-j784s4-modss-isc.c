/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 NAVSS MODSS DMSC-side initiator-side security controls
 *
 * The ISCs of the NAVSS module subsystem's master ports: MCU_NAVSS0
 * PROXY0.DST, SEC_PROXY0.DST and RINGACC0.DST (MCU_NAVSS0_MODSS_DMSC_ISC,
 * 0x45818000, 0x400 each) and NAVSS0 PROXY0.DST and SEC_PROXY0.DST
 * (NAVSS0_MODSS_DMSC_ISC, 0x45840000) and NAVSS0 RINGACC0.DST
 * (NAVSS0_UDMASS_DMSC_ISC, 0x458D0000, Priv-ID 4Ah). Registers: TI's
 * register workbook J784S4_Registers_Public_20250808 sheets
 * 184_MCU_NAVSS0_MODSS, 185_NAVSS0_MODSS_CFG_0 and 163_NAVSS0, the
 * _DMSC_ISC regions, generated into ti-j784s4-modss-isc.c.inc by
 * scripts/ti-j784s4-modss-isc-gen.py (6 endpoints, 36 registers; the
 * script checks the layout, field access types and resets assumed here).
 * Behaviour: TRM SPRUJ52E 3.2.3.1 and Figure 3-3.
 *
 * Per endpoint: REGION_0 CONTROL +0x0 (NOPRIV 27:26, PRIV 25:24, PASS 21,
 * NONSEC 20, SEC 19:16, PRIV_ID 15:8 reset = the port's Priv-ID, DEF 6 R
 * 0, CH_MODE 5, LOCK 4 R/W1TS, ENABLE 3:0), START_ADDRESS_L +0x10 (R/W),
 * START_ADDRESS_H +0x14 (15:0), END_ADDRESS_L +0x18 (31:12 R/W, 11:0 R
 * FFFh), END_ADDRESS_H +0x1C (15:0); DEF_CONTROL +0x20 (as CONTROL, DEF
 * 1, CH_MODE 0 and ENABLE Ah read-only). Reset: vd2gclk_mod_g_rst_n.
 *
 * Modelled: the registers with TI's access (reserved bits read 0, read-
 * only fields fixed), LOCK: once set (only a reset clears it) the
 * region's registers keep their values (REGION_0: CONTROL, START and END;
 * DEF_CONTROL its own), writes ignored and logged under -d guest_errors.
 * Function: ti_j784s4_modss_isc_apply() rewrites the Priv-ID, secure and
 * privilege of an access by the port's master (TRM 3.2.3.1: PRIV_ID
 * unless PASS, SEC = Ah sets secure, NONSEC clears it, PRIV / NOPRIV set
 * / clear the priv bits; REGION_0 when enabled in address mode and the
 * address in START..END, or enabled in channel mode (CH_MODE) and the
 * access's channel number (a ring access: its ring) equal to
 * START_ADDRESS_L 11:0, else DEF_CONTROL), for the firewalls and
 * null-error loggers downstream (ti_j784s4_unmod_who()). The masters by
 * TI Route ID (appendix 20250628 sheet 008): MCU_NAVSS0 PROXY0 DST 3616,
 * SEC_PROXY0 DST 3640, RINGACC0_DST 3624; NAVSS0 PROXY_0 DST 160,
 * SEC_PROXY_0 216. Of these only the MCU ring accelerator issues with its
 * Route ID (its ring memory reads and writes, hw/dma/ti-k3-ringacc.c);
 * the model's proxies push into their rings inside the ring accelerator
 * and the secure proxies keep their messages in their own buffers, so
 * their endpoints change nothing yet: logged under -d unimp once per
 * endpoint on the first changing write. Access: the firewall view in front of
 * 0x45800000 (TIFS only on silicon, set up by the DMSC alone) is
 * the firewall model's, not checked here.
 *
 * HW-VERIFY(navss): LOCK on REGION_0 CONTROL also freezes that region's START_ADDRESS and END_ADDRESS registers, and DEF_CONTROL's LOCK only DEF_CONTROL; TI: workbook: LOCK locks the region, its values then fixed, Figure 3-3: L is the config lock; check: from TIFS (or a TIFS-less HS-FS board's DMSC context) write 0x10 to 0x45818800, then write 0x12345000 to 0x45818810 and read it back (0: frozen)
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-modss-isc.h"

#include "ti-j784s4-modss-isc.c.inc"
QEMU_BUILD_BUG_ON(ARRAY_SIZE(ti_j784s4_modss_isc_endpoints) !=
                  TI_J784S4_MODSS_ISC_EPS);

#define W_CONTROL       0
#define W_START_L       4
#define W_START_H       5
#define W_END_L         6
#define W_END_H         7
#define W_DEF           8
#define CTL_LOCK        (1u << 4)
#define CTL_ENABLE_MASK 0xfu
#define CTL_CH_MODE     (1u << 5)
#define CTL_PRIVID_SHIFT 8
#define CTL_SEC_SHIFT   16
#define CTL_NONSEC      (1u << 20)
#define CTL_PASS        (1u << 21)
#define CTL_PRIV_SHIFT  24
#define CTL_NOPRIV_SHIFT 26
#define CTL_RW          0x0f3fff2fu     /* CONTROL's R/W fields */
#define DEF_RW          0x0f3fff00u     /* DEF_CONTROL's */
#define DEF_FIXED       0x4au           /* DEF 1, ENABLE Ah */

static const uint32_t isc_wmask[TI_J784S4_MODSS_ISC_WORDS] = {
    [W_CONTROL] = CTL_RW, [W_START_L] = 0xffffffff, [W_START_H] = 0xffff,
    [W_END_L] = 0xfffff000, [W_END_H] = 0xffff, [W_DEF] = DEF_RW,
};

/*
 * The master of each endpoint by TI Route ID (appendix 20250628 sheet
 * 008; endpoints in ti_j784s4_modss_isc_endpoints[] order) and whether a
 * device model issues with it.
 */
#define ISC_NO_ROUTE    0xffffu         /* no Route ID: never matched */

static const struct {
    uint16_t routeid;
    bool issued;
} isc_route[TI_J784S4_MODSS_ISC_EPS] = {
    { 3616, false },    /* MCU_NAVSS0_PROXY0 DST */
    { 3640, false },    /* MCU_NAVSS0_SEC_PROXY0 DST */
    { 3624, true },     /* MCU_NAVSS0_RINGACC0 RINGACC0_DST */
    { 160, false },     /* NAVSS0_PROXY_0 DST */
    { 216, false },     /* NAVSS0_SEC_PROXY_0 SEC_PROXY0 */
    /*
     * NAVSS0 RINGACC0 DST (NAVSS_UDMASS_DMSC_ISC): sheet 008 lists no
     * Route ID for it, so nothing is matched to it (never Route ID 0,
     * which an access without a route carries).
     */
    { ISC_NO_ROUTE, false },
};

/* HW-VERIFY(navss): the MCU ring accelerator's ring memory accesses (Route ID 3624) leave through MCU_NAVSS0 MODSS DMSC ISC RINGACC0_DST (0x45818800) and take its Priv-ID, secure and priv rewrite, REGION_0 by address, or in channel mode (CH_MODE 1) by the ring number as channel ID (START_ADDRESS_L 11:0; HW-VERIFY(navss) mark in hw/dma/ti-k3-ringacc.c), else DEF_CONTROL, after any per-ring rewrite of MCU_NAVSS0_UDMASS_RINGACC0_ISC (0x45820000, not applied by the model); TI: the appendix ISC sheet (003) gives RINGACC0_DST's ISC at 0x45818800 with Priv-ID 0x52 and the Route ID sheet (008) RINGACC0_DST 3624, TRM 3.2.3.1 the fields; silent on how the per-ring ISC and the port ISC combine and on the channel number of a ring access; check: on the EVM from TIFS-privileged code set a firewall region over 4 KB of MCU MSRAM allowing only Priv-ID 0x55, aim an MCU ring at it and push one element (MCU UDMA or a CPU push to 0x2B000000 + 0x1000 r + 0x3F8): blocked with DATA2 PRIV_ID 0x52; then 0x45818820 = 0x00005500 (DEF_CONTROL PRIV_ID 0x55) and push again: the element lands */
bool ti_j784s4_modss_isc_apply(TIJ784S4ModssIsc *s, uint16_t routeid,
                               uint64_t addr, int chan,
                               TIK3CbassIscAttrs *a)
{
    const uint32_t *r;
    uint32_t c, p;
    int ep;

    if (!s || routeid == ISC_NO_ROUTE) {
        return false;
    }
    for (ep = 0; ep < TI_J784S4_MODSS_ISC_EPS; ep++) {
        if (isc_route[ep].routeid == routeid) {
            break;
        }
    }
    if (ep == TI_J784S4_MODSS_ISC_EPS) {
        return false;
    }
    r = s->regs[ep];
    c = r[W_DEF];
    if ((r[W_CONTROL] & CTL_ENABLE_MASK) == 0xa &&
        (r[W_CONTROL] & CTL_CH_MODE)) {
        /* channel mode: START_ADDRESS_L 11:0 is the channel number */
        if (chan >= 0 && (uint32_t)chan == (r[W_START_L] & 0xfff)) {
            c = r[W_CONTROL];
        }
    } else if ((r[W_CONTROL] & CTL_ENABLE_MASK) == 0xa) {
        uint64_t lo = ((uint64_t)r[W_START_H] << 32 | r[W_START_L]) &
                      ~0xfffULL;
        uint64_t hi = (uint64_t)r[W_END_H] << 32 | r[W_END_L];

        if (addr >= lo && addr <= hi) {
            c = r[W_CONTROL];
        }
    }
    if (!(c & CTL_PASS)) {
        a->privid = (c >> CTL_PRIVID_SHIFT) & 0xff;
    }
    if (((c >> CTL_SEC_SHIFT) & 0xf) == 0xa) {
        a->secure = true;
    } else if (c & CTL_NONSEC) {
        a->secure = false;
    }
    p = a->priv ? 1 : 0;
    p |= (c >> CTL_PRIV_SHIFT) & 3;
    p &= ~((c >> CTL_NOPRIV_SHIFT) & 3);
    a->priv = p != 0;
    return true;
}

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
    TIJ784S4ModssIscPort *p = opaque;
    int w;

    if (!isc_word(off, &w)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-modss-isc: %s: read of "
                      "reserved offset 0x%" HWADDR_PRIx "\n",
                      ti_j784s4_modss_isc_endpoints[p->ep].name, off);
        return 0;
    }
    return p->s->regs[p->ep][w];
}

static void isc_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4ModssIscPort *p = opaque;
    uint32_t *r = p->s->regs[p->ep];
    const char *name = ti_j784s4_modss_isc_endpoints[p->ep].name;
    uint32_t lock, nv;
    int w;

    if (!isc_word(off, &w)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-modss-isc: %s: write of "
                      "reserved offset 0x%" HWADDR_PRIx ", ignored\n",
                      name, off);
        return;
    }
    lock = (w == W_DEF ? r[W_DEF] : r[W_CONTROL]) & CTL_LOCK;
    if (lock) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-modss-isc: %s: write of "
                      "0x%" PRIx64 " at 0x%" HWADDR_PRIx " to a locked "
                      "region, ignored\n", name, val, off);
        return;
    }
    nv = (r[w] & ~isc_wmask[w]) | (val & isc_wmask[w]);
    if (w == W_CONTROL || w == W_DEF) {
        nv |= val & CTL_LOCK;                   /* R/W1TS */
    }
    if (nv != r[w] && !isc_route[p->ep].issued && !p->s->logged[p->ep]) {
        p->s->logged[p->ep] = true;
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-modss-isc: %s: configured; "
                      "the port's master issues no transaction in the "
                      "model, nothing is rewritten\n", name);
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
    TIJ784S4ModssIsc *s = TI_J784S4_MODSS_ISC(dev);

    memset(s->regs, 0, sizeof(s->regs));
    for (int e = 0; e < TI_J784S4_MODSS_ISC_EPS; e++) {
        uint32_t id = ti_j784s4_modss_isc_endpoints[e].privid << 8;

        s->regs[e][W_CONTROL] = id;
        s->regs[e][W_END_L] = 0xfff;
        s->regs[e][W_DEF] = id | DEF_FIXED;
    }
}

static void isc_init(Object *obj)
{
    TIJ784S4ModssIsc *s = TI_J784S4_MODSS_ISC(obj);

    for (int e = 0; e < TI_J784S4_MODSS_ISC_EPS; e++) {
        s->port[e].s = s;
        s->port[e].ep = e;
        memory_region_init_io(&s->iomem[e], obj, &isc_ops, &s->port[e],
                              ti_j784s4_modss_isc_endpoints[e].name,
                              TI_J784S4_MODSS_ISC_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[e]);
    }
}

static const VMStateDescription vmstate_isc = {
    .name = TYPE_TI_J784S4_MODSS_ISC,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(regs, TIJ784S4ModssIsc,
                               TI_J784S4_MODSS_ISC_EPS,
                               TI_J784S4_MODSS_ISC_WORDS),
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
    .name = TYPE_TI_J784S4_MODSS_ISC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4ModssIsc),
    .instance_init = isc_init,
    .class_init = isc_class_init,
};

static void isc_register_types(void)
{
    type_register_static(&isc_info);
}

type_init(isc_register_types)
