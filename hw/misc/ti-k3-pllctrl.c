/*
 * TI K3 PLL controller: PLLCTRL0 (0x00410000, after MAIN PLL0) and
 * WKUP_PLLCTRL0 (0x42010000, after MCU PLL0) of the J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance (TI's register workbook J784S4_Registers_Public_20250808 has
 * no PLLCTRL sheet: index.md's 252 sheet names and every sheet's register
 * names searched for PLLCTRL, PLLCTL, PLLDIV, PLLCMD, PLLSTAT, ALNCTL,
 * DCHANGE, CKEN, CKSTAT, SYSTAT, 2026-11-29; the appendix names the
 * instances only, 005-target-firewalls.csv l.5, l.43):
 * - Instances and size: TRM SPRUJ52E Table 2-1 (03-2-memory-maps.md l.75,
 *   l.3672: 512 B each); 5.4.8.6 (03-5-4-clocking.md l.4958-4983): two
 *   controllers, for PLL0 and MCU_PLL0, one divider PLLDIV0 -> SYSCLK0,
 *   PLLCTRL_POSTDIV not supported.
 * - Fields the TRM names: 5.4.8.10.2 Table 5-55 (l.5117-5150, 5176):
 *   PLLCTL[0] PLLEN, PLLCTL[5] PLLENSRC, PLLSTAT[0] GOSTAT, PLLCMD[0]
 *   GOSET, PLLDIV1 = 0x8000 "enable divider and divide by 1", PLLDIV2 =
 *   0x00, ALNCTL = 3, GOSET "to initiate the divider change".
 * - Offsets (the TRM gives none): TI's TF-A v2.16 drivers/ti/clk/
 *   ti_clk_pllctrl.c l.24-29 (PLLCTRL 0x100 PLLEN bit 0, PLLENSRC bit 5;
 *   PLLSTAT 0x13c, LOCK bit 1; l.42-61: with PLLENSRC set SYSCLKOUT follows
 *   LOCK, else PLLEN); TI's U-Boot 11.02.18 R5 clk-data (downloads/
 *   uboot-j784s4-clk-data/clk-data.c l.297, 409, 419, 420): CHIP_DIV1 at
 *   +0x118, CHIP_DIV24 at +0x11c, bits 4:0, divide by field + 1 (TF-A
 *   plat/ti/k3low ti_clocks.c l.1963-1975 the same, max_div 32); the rest
 *   of TI's PLL controller map from TI Linux 11.02.18 drivers/clk/davinci/
 *   pll.c l.34-73 (REVID 0x000, PLLCMD 0x138, ALNCTL 0x140, DCHANGE 0x144,
 *   CKEN 0x148, CKSTAT 0x14c, SYSTAT 0x150; PLLCTL bits PLLPWRDN 1, PLLRST
 *   3, PLLDIS 4, CLKMODE 8; PLLDIVn ratio 4:0, enable bit 15).
 * - Resets: a choice made for him, the state TI's ROM leaves (TRM
 *   5.4.8.10.1.2: the ROM takes MCU_PLL0 out of bypass "to propagate
 *   MCU_PLL0 clock to WKUP_PLLCTRL0"): PLLDIV1 0x8000 and PLLDIV2 0 (the
 *   values of Table 5-55), PLLCTL 0x20 (PLLENSRC: SYSCLKOUT follows the
 *   PLL's lock; inferred from Table 5-55 clearing PLLENSRC before using
 *   PLLEN). PLLSTAT LOCK: the lock of the PLL under the controller
 *   (MCU_PLL0 / PLL0), as the SoC reports it; 1 without one. REVID: no
 *   value in TI's documents we hold (searched as above, and TI Linux,
 *   U-Boot, TF-A): reads 0.
 * - Behaviour: a PLLDIVn write is held (DCHANGE bit n - 1) until GOSET goes
 *   from 0 to 1, then applies at once (GOSTAT reads 0), whatever ALNCTL
 *   holds: ALNn aligns the dividers' phases only, which QEMU has no edge
 *   for. DnEN, ALNCTL and PLLCTL's other bits are stored, not acted on (TI's TF-A and U-Boot read
 *   the ratio field only). The Linux map's other registers (OCSEL,
 *   PLLSECCTL, PLLM, PREDIV, PLLDIV3-9, OSCDIV, POSTDIV, BPDIV, CKEN,
 *   CKSTAT, SYSTAT) the TRM does not name for the K3 controller (one PLL
 *   outside it, no POSTDIV): a stub, writes stored and read back (CKSTAT
 *   and SYSTAT read-only, as TI Linux reads them), reset 0 (no reset in
 *   TI's documents we hold), each access logged under -d unimp. Other
 *   offsets: read 0, writes dropped, logged.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/misc/ti-k3-pllctrl.h"
#include "migration/vmstate.h"

/* HW-VERIFY(clk): PLLCTRL0 (0x00410000) and WKUP_PLLCTRL0 (0x42010000) use the DaVinci/Keystone PLL controller register offsets: REVID 000h, PLLCTL 100h, PLLDIV1 118h, PLLDIV2 11Ch, PLLCMD 138h, PLLSTAT 13Ch (LOCK bit 1), ALNCTL 140h, DCHANGE 144h; TI: TRM SPRUJ52E 5.4.8.10.2 Table 5-55 names the registers and fields but gives no offsets, and the register workbook has no PLLCTRL sheet; offsets from TI TF-A v2.16 drivers/ti/clk/ti_clk_pllctrl.c l.24-29, TI U-Boot 11.02.18 clk-data.c (CHIP_DIV1 +118h, CHIP_DIV24 +11Ch) and TI Linux drivers/clk/davinci/pll.c l.34-73; check: at the U-Boot or Linux prompt md.l 0x00410100 0x14 and md.l 0x42010100 0x14 (devmem2 0x00410118 w for one): PLLDIV1 at +118h should read 0x8000 (enabled, / 1) and PLLSTAT at +13Ch a value with bit 1 set */
#define R_REVID     0x000
#define R_PLLCTL    0x100
#define R_PLLDIV1   0x118
#define R_PLLDIV2   0x11c
#define R_PLLCMD    0x138
#define R_PLLSTAT   0x13c
#define R_ALNCTL    0x140
#define R_DCHANGE   0x144

#define PLLCTL_PLLEN        (1U << 0)
#define PLLCTL_PLLENSRC     (1U << 5)
#define PLLCTL_MASK         0x13b       /* bits 0, 1, 3, 4, 5, 8 */
#define PLLDIV_MASK         0x801f      /* DnEN 15, RATIO 4:0 */
#define PLLDIV_RATIO        0x1f
#define PLLCMD_GOSET        (1U << 0)
#define PLLSTAT_LOCK        (1U << 1)
#define ALNCTL_MASK         0x3         /* ALN1, ALN2 (Table 5-55: 3) */

/* TI Linux davinci/pll.c l.36-58: the map's registers not modelled above */
/* HW-VERIFY(clk): the DaVinci PLL controller registers the TRM does not name for the K3 controller (OCSEL 104h, PLLSECCTL 108h, PLLM 110h, PREDIV 114h, PLLDIV3 120h, OSCDIV 124h, POSTDIV 128h, BPDIV 12Ch, CKEN 148h, CKSTAT 14Ch, SYSTAT 150h, PLLDIV4-9 160h-174h) exist in PLLCTRL0 / WKUP_PLLCTRL0, reset to 0 and read back what is written (CKSTAT, SYSTAT read-only); TI: silent: TRM SPRUJ52E 5.4.8.6 says one divider and "PLLCTRL_POSTDIV not supported"; the map is TI Linux drivers/clk/davinci/pll.c l.34-73, by analogy with the older IP; check: md.l 0x00410100 0x20 at the U-Boot prompt and note every non-zero word outside 100h, 118h, 11Ch, 138h, 13Ch, 140h, 144h; writing them is not advised on a running SoC */
static bool ti_k3_pllctrl_stub(hwaddr addr, bool *ro)
{
    *ro = addr == 0x14c || addr == 0x150;           /* CKSTAT, SYSTAT */
    switch (addr) {
    case 0x104: case 0x108: case 0x110: case 0x114: /* OCSEL..PREDIV */
    case 0x120: case 0x124: case 0x128: case 0x12c: /* PLLDIV3..BPDIV */
    case 0x148: case 0x14c: case 0x150:             /* CKEN..SYSTAT */
    case 0x160: case 0x164: case 0x168: case 0x16c: /* PLLDIV4-9 */
    case 0x170: case 0x174:
        return true;
    default:
        return false;
    }
}

static const uint32_t plldiv_reset[TI_K3_PLLCTRL_NDIV] = { 0x8000, 0 };

uint32_t ti_k3_pllctrl_div(TIK3PllCtrlState *s, unsigned n)
{
    assert(n < TI_K3_PLLCTRL_NDIV);
    return s->ratio[n] + 1;
}

/* HW-VERIFY(clk): SYSCLKOUT of a PLL controller is the PLL (PLL0 / MCU_PLL0 HSDIV0 output) while PLLCTL.PLLENSRC is set, and with PLLENSRC clear the PLL if PLLEN = 1, else the bypass reference (HFOSC0 as MAIN_PLL0_CLKSEL / MCU_PLL_CLKSEL select it); TI: TRM SPRUJ52E Table 5-55 gives only the sequence (clear PLLENSRC, clear PLLEN, program, set PLLEN); the rule is TI TF-A v2.16 drivers/ti/clk/ti_clk_pllctrl.c l.42-61; check: no safe direct check (it switches the domain's SYSCLK0 to 19.2 MHz); closest: from JTAG with the A72s halted clear bits 5 and 0 of PLLCTL 0x00410100 and measure MAIN_SYSCLK0 on OBSCLK0, or time a MAIN timer clocked from MAIN_SYSCLK0 against one on HFOSC0, then set bit 0 again */
/*
 * PLLSTAT.LOCK: the lock of the PLL the controller sits on (PLL0 /
 * MCU_PLL0, its STAT.LOCK), read through the SoC's callback; without one
 * the PLL is taken as locked.
 */
/* HW-VERIFY(clk): PLLSTAT.LOCK (bit 1) of PLLCTRL0 / WKUP_PLLCTRL0 follows STAT.LOCK of MAIN PLL0 / MCU PLL0, so with No boot (no PLL locked) it reads 0 and SYSCLKOUT is the bypass reference while PLLENSRC is set; TI: TRM SPRUJ52E 4.3.3 says no PLL is locked in No boot and 4.2.3 Figure 4-3 has the SMS ROM configure PLLCTRL and lock the MCU PLL, Table 5-55 names PLLSTAT.LOCK without its source; TI TF-A v2.16 ti_clk_pllctrl.c l.42-61 takes SYSCLKOUT from LOCK when PLLENSRC is set; check: EVM in No boot (MCU_BOOTMODE[5:3] 111, BOOTMODE[0] 1, BOOTMODE[4] 1), attach CCS after power-on, read 0x4201013C and 0x0041013C: bit 1 clear means the model is right */
static bool ti_k3_pllctrl_locked(TIK3PllCtrlState *s)
{
    return s->lock_fn ? s->lock_fn(s->lock_opaque) : true;
}

bool ti_k3_pllctrl_pll_selected(TIK3PllCtrlState *s)
{
    if (s->pllctl & PLLCTL_PLLENSRC) {
        return ti_k3_pllctrl_locked(s);
    }
    return s->pllctl & PLLCTL_PLLEN;
}

void ti_k3_pllctrl_set_lock_source(TIK3PllCtrlState *s,
                                   bool (*fn)(void *), void *opaque)
{
    s->lock_fn = fn;
    s->lock_opaque = opaque;
}

void ti_k3_pllctrl_set_notify(TIK3PllCtrlState *s, void (*fn)(void *),
                              void *opaque)
{
    s->notify = fn;
    s->notify_opaque = opaque;
}

static void ti_k3_pllctrl_changed(TIK3PllCtrlState *s)
{
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

static uint64_t ti_k3_pllctrl_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3PllCtrlState *s = opaque;

    switch (addr) {
    /* HW-VERIFY(clk): PLLCTRL0 / WKUP_PLLCTRL0 REVID (offset 000h) reads 0; TI: silent: no value in the TRM, the workbook, TI Linux, U-Boot or TF-A (searched, see the head of hw/misc/ti-k3-pllctrl.c); check: md.l 0x00410000 1 and md.l 0x42010000 1 at the U-Boot prompt (devmem2 0x00410000 w from Linux): note the value; nothing of TI's software reads it */
    case R_REVID:
        return 0;
    case R_PLLCTL:
        return s->pllctl;
    case R_PLLDIV1:
    case R_PLLDIV2:
        return s->plldiv[(addr - R_PLLDIV1) / 4];
    case R_PLLCMD:
        return s->pllcmd;
    case R_PLLSTAT:
        /* HW-VERIFY(clk): a PLLDIVn ratio written to PLLCTRL0 / WKUP_PLLCTRL0 is held (DCHANGE bit n-1 set) until PLLCMD.GOSET goes 0 to 1, then applies at once: PLLSTAT.GOSTAT (bit 0) always reads 0, PLLSTAT.LOCK (bit 1) the PLL's lock; TI: TRM SPRUJ52E Table 5-55: GOSET "to initiate the divider change" and a wait for GOSTAT to clear; no timing, and DCHANGE is from TI Linux drivers/clk/davinci/pll.c only; check: side effect: PLLDIV1 divides MAIN_SYSCLK0 / MCU_SYSCLK0, the whole domain's bus clock, so do it from JTAG with the SoC otherwise idle: write PLLDIV2 0x4201011C = 0x8001 (CHIP_DIV24, the safer one), read DCHANGE 0x42010144 (model: 0x2), write PLLCMD 0x42010138 = 1, read PLLSTAT 0x4201013C at once (model: GOSTAT already 0) and DCHANGE (model: 0) */
        /* GOSTAT 0: a GO completes at once */
        return ti_k3_pllctrl_locked(s) ? PLLSTAT_LOCK : 0;
    case R_ALNCTL:
        return s->alnctl;
    case R_DCHANGE:
        return s->dchange;
    default: {
        bool ro, stub = ti_k3_pllctrl_stub(addr, &ro);

        qemu_log_mask(LOG_UNIMP, "%s: read of %s offset 0x%03"
                      HWADDR_PRIx "\n", __func__,
                      stub ? "stub" : "unmodelled", addr);
        return stub ? s->other[addr / 4] : 0;
    }
    }
}

static void ti_k3_pllctrl_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    TIK3PllCtrlState *s = opaque;
    unsigned n;
    bool sel;

    switch (addr) {
    case R_REVID:
    case R_PLLSTAT:
    case R_DCHANGE:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only offset 0x%03"
                      HWADDR_PRIx "\n", __func__, addr);
        return;
    case R_PLLCTL:
        sel = ti_k3_pllctrl_pll_selected(s);
        s->pllctl = val & PLLCTL_MASK;
        if (sel != ti_k3_pllctrl_pll_selected(s)) {
            ti_k3_pllctrl_changed(s);
        }
        return;
    case R_PLLDIV1:
    case R_PLLDIV2:
        n = (addr - R_PLLDIV1) / 4;
        s->plldiv[n] = val & PLLDIV_MASK;
        if ((s->plldiv[n] & PLLDIV_RATIO) != s->ratio[n]) {
            s->dchange |= 1U << n;
        } else {
            s->dchange &= ~(1U << n);
        }
        return;
    case R_PLLCMD:
        if ((val & PLLCMD_GOSET) && !(s->pllcmd & PLLCMD_GOSET)) {
            bool changed = s->dchange != 0;

            for (n = 0; n < TI_K3_PLLCTRL_NDIV; n++) {
                s->ratio[n] = s->plldiv[n] & PLLDIV_RATIO;
            }
            s->dchange = 0;
            if (changed) {
                ti_k3_pllctrl_changed(s);
            }
        }
        s->pllcmd = val & PLLCMD_GOSET;
        return;
    case R_ALNCTL:
        /* HW-VERIFY(clk): ALNCTL ALN1/ALN2 only align the SYSCLK dividers' phases at a GO: a GOSET applies every held PLLDIVn ratio whatever ALNn says, and an ALNCTL write alone changes no rate and leaves DCHANGE as it was; TI: TRM SPRUJ52E Table 5-55 sets ALNCTL = 3 before GOSET and gives no meaning of the bits, no register sheet; the reading is that of the DaVinci / KeyStone PLL controller (ALNn 0: the new ratio at once after GOSET, 1: aligned with the other ALN dividers); check: from JTAG with the SoC otherwise idle, write WKUP_PLLCTRL0 ALNCTL 0x42010140 = 0, PLLDIV2 0x4201011C = 0x8001, PLLCMD 0x42010138 = 0 then 1, and read DCHANGE 0x42010144 (model: 0) and the CHIP_DIV24 clock's rate on a DCC (model: halved) */
        s->alnctl = val & ALNCTL_MASK;
        return;
    default: {
        bool ro, stub = ti_k3_pllctrl_stub(addr, &ro);

        qemu_log_mask(LOG_UNIMP, "%s: write of %s offset 0x%03"
                      HWADDR_PRIx " = 0x%08" PRIx64 "\n", __func__,
                      stub ? "stub" : "unmodelled", addr, val);
        if (stub && !ro) {
            s->other[addr / 4] = val;
        }
        return;
    }
    }
}

static const MemoryRegionOps ti_k3_pllctrl_ops = {
    .read = ti_k3_pllctrl_read,
    .write = ti_k3_pllctrl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ti_k3_pllctrl_reset(DeviceState *dev)
{
    TIK3PllCtrlState *s = TI_K3_PLLCTRL(dev);
    unsigned n;

    /* HW-VERIFY(clk): PLLCTRL0 / WKUP_PLLCTRL0 after the ROM: PLLCTL = 20h (PLLENSRC set, PLLEN 0), PLLDIV1 = 8000h, PLLDIV2 = 0, PLLCMD 0, ALNCTL 0, PLLSTAT.LOCK 1; TI: silent on reset values (no register sheet); PLLDIV1 8000h and PLLDIV2 0 are the values of TRM SPRUJ52E Table 5-55's sequence, PLLCTL 20h is inferred from that sequence clearing PLLENSRC before using PLLEN, and 5.4.8.10.1.2 says the ROM takes MCU_PLL0 out of bypass; check: with JTAG on the MCU R5F halted at the first instruction of tiboot3 (before the SPL's clock init), or else at the U-Boot prompt, read 0x42010100 (PLLCTL), 0x42010118, 0x4201011C, 0x42010138, 0x4201013C, 0x42010140 and the same at 0x004101xx */
    s->pllctl = PLLCTL_PLLENSRC;
    for (n = 0; n < TI_K3_PLLCTRL_NDIV; n++) {
        s->plldiv[n] = plldiv_reset[n];
        s->ratio[n] = plldiv_reset[n] & PLLDIV_RATIO;
    }
    s->pllcmd = 0;
    s->alnctl = 0;
    s->dchange = 0;
    memset(s->other, 0, sizeof(s->other));
}

static void ti_k3_pllctrl_init(Object *obj)
{
    TIK3PllCtrlState *s = TI_K3_PLLCTRL(obj);

    memory_region_init_io(&s->iomem, obj, &ti_k3_pllctrl_ops, s,
                          TYPE_TI_K3_PLLCTRL, TI_K3_PLLCTRL_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const VMStateDescription vmstate_ti_k3_pllctrl = {
    .name = TYPE_TI_K3_PLLCTRL,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pllctl, TIK3PllCtrlState),
        VMSTATE_UINT32_ARRAY(plldiv, TIK3PllCtrlState, TI_K3_PLLCTRL_NDIV),
        VMSTATE_UINT32_ARRAY(ratio, TIK3PllCtrlState, TI_K3_PLLCTRL_NDIV),
        VMSTATE_UINT32(pllcmd, TIK3PllCtrlState),
        VMSTATE_UINT32(alnctl, TIK3PllCtrlState),
        VMSTATE_UINT32(dchange, TIK3PllCtrlState),
        VMSTATE_UINT32_ARRAY(other, TIK3PllCtrlState, TI_K3_PLLCTRL_SIZE / 4),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_pllctrl_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_pllctrl_reset);
    dc->vmsd = &vmstate_ti_k3_pllctrl;
    dc->desc = "TI K3 PLL controller";
}

static const TypeInfo ti_k3_pllctrl_info = {
    .name = TYPE_TI_K3_PLLCTRL,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3PllCtrlState),
    .instance_init = ti_k3_pllctrl_init,
    .class_init = ti_k3_pllctrl_class_init,
};

static void ti_k3_pllctrl_register_types(void)
{
    type_register_static(&ti_k3_pllctrl_info);
}

type_init(ti_k3_pllctrl_register_types)
