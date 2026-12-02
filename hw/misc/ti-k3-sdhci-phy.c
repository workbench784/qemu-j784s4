/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 SDHCI PHY register-file stub (AM64x)
 *
 * RAM-backed SDHCI companion PHY window. Drive and delay registers are stored
 * as written. PHY_STAT1 reports CALDONE (bit 1) and DLLRDY (bit 0) set, so
 * calibration resp. DLL lock complete immediately.
 *
 * Nothing behind the stored values is modelled (delay chains, drive
 * strength, DLL trim, CTL_CFG slot type): the first write to each
 * register is logged as LOG_UNIMP with its offset and value (one line per
 * register for the device's lifetime, so the driver's repeated writes at
 * each clock change don't flood the log), and every access is traced
 * (ti_k3_sdhci_phy_read/_write); log lines and traces name the instance
 * by its QOM path. The J784S4 uses the stub for main_sdhci0's
 * SS window too (TI's sdhci_am654 "ti,j721e-sdhci-8bit": PDB, then a
 * CALDONE poll at probe; the DLLRDY poll only for DDR52/HS200/HS400), and
 * for main_sdhci1's ("ti,j721e-sdhci-4bit": no DLL, no status poll; tap
 * delays, IOMUX and slot type only).
 *
 * J784S4 (property ti-regs set; TRM SPRUJ52E 12.3.6, register workbook
 * sheets 161/160 mmc_sscfg; TI's sdhci_am654.c and U-Boot am654_sdhci.c as
 * the second reading):
 * - CTL_CFG_2/3 are the host's Capabilities (low word CTL_CFG_2 with the
 *   64-bit V3/V4 bits 28/27 the core ties to 1, high word CTL_CFG_3),
 *   CTL_CFG_4/5 its Maximum Current, CTL_CFG_6-14 its Preset Value 0-8:
 *   pushed to the host (link "sdhci") at reset, on each write and after
 *   migration. CTL_CFG_1 TUNINGCOUNT is the number of taps of the host's
 *   tuning procedure (sdhci "tuning-count"); CQFMUL/CQFVAL are the host's
 *   CQ_CAPABILITIES ITCFMUL/ITCFVAL (link "cqhci", the CQHCI registers;
 *   TI's resets agree: CTL_CFG_1 201030C8h, CQ_CAPABILITIES 30C8h);
 *   ASYNCWKUPENA is stored (no wakeup model).
 * - CTL_STAT_1 SDHC_CMDIDLE follows the host's Command Inhibit (CMD); the
 *   debug buses (CTL_STAT_1-6 15:0) read TI's resets (contents not
 *   documented).
 * - CALIO: a rising PDB with EN_RTRIM 1, or a rising RETRIM while PDB is
 *   1, runs the IO calibration: CALDONE 1 after "calib-ns" of virtual
 *   time (default 2 us), RTRIM keeps its reset Eh (the result for the
 *   board's resistor is not known), EXR_NINST 0 (resistor present). PDB 0
 *   powers CALIO down: CALDONE 0.
 * - DLL: DLLRDY reads 1 once ENDLL has been 1 for "dll-lock-ns" of
 *   virtual time (default 20 us) while the host's SDCLK lies in the range
 *   PHY_CTRL_5 FRQSEL selects (0: 170-200 MHz ... 7: 200-225 MHz); a
 *   change of FRQSEL or of the DLL trim restarts the lock.
 * - PHY_CTRL_1 IOMUX_ENABLE (MMCSD1; reset 1, "Set 1 for GPIO. Set 0 for
 *   eMMC/SD"): while it is 1 the pads are off the controller and the
 *   host's commands reach no card (sdhci_set_pads_off()); TI's drivers
 *   clear it before the first command (Linux sdhci_am654.c
 *   sdhci_am654_init(), U-Boot am654_sdhci.c, IOMUX_PRESENT for
 *   j721e-sdhci-4bit). The property "iomux-gating" (default on) set off
 *   gives the other reading: the bit is stored only.
 *   HW-VERIFY(mmc): with MMCSD1's PHY_CTRL_1 IOMUX_ENABLE (0x04FB8100 bit
 *   31) at 1 the card answers no command (the model's default; property
 *   "iomux-gating" off models the other reading); TI: sheet 159 "Set 1
 *   for GPIO. Set 0 for eMMC/SD", silent on the controller's view;
 *   check: U-Boot on the EVM with an SD card: `mw.l 0x04fb8100
 *   0x80000000`, then `mmc dev 1; mmc rescan`: no card found if the
 *   default is right
 * - Receive taps: with the DLL on, or the delay chain selected
 *   (SELDLYRXCLK) with ITAPDLYENA, ITAPDLYSEL picks the sample point;
 *   while ITAPCHGWIN is 1 the RX clock is gated. Either way a failing
 *   sample point raises rx-fail (below).
 * - BIST (12.3.6.3.6, Table 12-289): while BISTENABLE is 1 the BIST owns
 *   the PHY's data path and the host's commands reach no card
 *   (sdhci_set_pads_off(), as MMCSD1's IOMUX_ENABLE does); a rising
 *   BISTSTART with BISTENABLE and SDCLK running ends at once with
 *   BISTDONE; BISTSTATUS is, for the HS200 modes (BISTMODE 0 DLL, 1
 *   delay chain), one bit per RX tap, set where the tap passes (the
 *   complement of itap-fail-mask; 0 with mode 0 and no DLL lock), else
 *   bit 0 the pass/fail (1, or 0 for a DLL mode without lock, or a
 *   reserved mode). BISTSTART 0 clears BISTDONE.
 * - Drive strength, pulls, open drain, output taps, STRBSEL, CLKBUFSEL,
 *   DLL_TRM_ICP, TESTCTRL: stored; electrical settings with no digital
 *   effect to model (TESTCTRL's IO tests report nowhere TI documents).
 *
 * HS200 tuning: with the DLL on (PHY_CTRL1 ENDLL), the receive tap
 * PHY_CTRL4 ITAPDLYSEL picks a sample point; those whose bit is set in the
 * property itap-fail-mask fail, and the GPIO output "rx-fail" tells the
 * host (its "data-crc-error" input) to end reads with a data CRC error.
 * TI's sdhci_am654 tunes by sending CMD21 at each of the 32 taps and
 * wants at least one failing and one passing tap. Default 0: no tap
 * fails (the AM64x and the cards that never tune are unchanged).
 *
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-sdhci-phy.h"
#include "hw/sd/sdhci.h"
#include "hw/misc/ti-k3-regstub.h"
#include "trace.h"

#include "ti-k3-sdhci-phy-j784s4.c.inc"

static const TIK3SdhciPhyReg *ti_k3_sdhci_phy_reg(TIK3SdhciPhyState *s,
                                                  hwaddr addr)
{
    for (const TIK3SdhciPhyReg *r = s->table; r->off != 0xffff; r++) {
        if (r->off == addr) {
            return r;
        }
    }
    return NULL;
}

/* Read-side OR masks: {offset, bits}. */
static const struct {
    hwaddr offset;
    uint32_t bits;
} sdhci_phy_status_bits[] = {
    /* PHY_STAT1: CALDONE (bit 1) | DLLRDY (bit 0) */
    { 0x130, 0x3 },
};

#define CTL_CFG_1           0x010
#define CQ_CAPABILITIES     0x204   /* in the host's CQHCI registers */
#define CTL_CFG_1_TUNINGCOUNT_SHIFT 24
#define CTL_CFG_2           0x014
#define CTL_CFG_3           0x018
#define CTL_CFG_4           0x01c
#define CTL_CFG_5           0x020
#define CTL_CFG_6           0x024
#define CTL_CFG_14          0x044
#define CTL_STAT_1          0x060
#define CTL_STAT_1_CMDIDLE  (1u << 31)
#define PHY_CTRL1           0x100
#define PHY_CTRL1_PDB       (1u << 0)
#define PHY_CTRL1_ENDLL     (1u << 1)
#define PHY_CTRL1_EN_RTRIM  (1u << 16)
#define PHY_CTRL1_RETRIM    (1u << 17)
#define PHY_CTRL1_IOMUX_ENABLE (1u << 31)
#define PHY_CTRL4           0x10c
#define PHY_CTRL4_ITAPDLYSEL 0x1f
#define PHY_CTRL4_ITAPDLYENA (1u << 8)
#define PHY_CTRL4_ITAPCHGWIN (1u << 9)
#define PHY_CTRL5           0x110
#define PHY_CTRL5_SELDLYRXCLK (1u << 16)
#define PHY_CTRL6           0x114
#define PHY_CTRL6_BISTSTART (1u << 30)
#define PHY_CTRL6_BISTENABLE (1u << 31)
#define PHY_STAT1           0x130
#define PHY_STAT1_DLLRDY    (1u << 0)
#define PHY_STAT1_CALDONE   (1u << 1)
#define PHY_STAT1_BISTDONE  (1u << 3)
#define PHY_STAT2           0x134
#define CAP_64BIT_V3_V4     ((1ull << 28) | (1ull << 27))

#define R(off) (s->regs[(off) >> 2])

/* the J784S4 model's PHY: TI tables with a DLL and CALIO (MMCSD0) */
static bool ti_k3_sdhci_phy_has_dll(TIK3SdhciPhyState *s)
{
    return s->table && s->has_dll;
}

static bool ti_k3_sdhci_phy_dll_locked(TIK3SdhciPhyState *s)
{
    /* PHY_CTRL_5 FRQSEL ranges, MHz (sheet 161) */
    static const uint16_t lo[8] = { 170, 140, 110, 80, 50, 250, 225, 200 };
    static const uint16_t hi[8] = { 200, 170, 140, 110, 80, 275, 250, 225 };
    unsigned f = (R(PHY_CTRL5) >> 8) & 7;
    uint64_t hz;

    if (!(R(PHY_CTRL1) & PHY_CTRL1_ENDLL)) {
        return false;
    }
    /*
     * HW-VERIFY(mmc): MMCSD0's DLL locks 20 us after ENDLL rises (or
     * FRQSEL changes): PHY_STAT_1 DLLRDY (0x04F88130 bit 0) reads 0
     * before and 1 after; TI: sheet 161 PHY_STAT_1 DLLRDY "DLL loop is
     * locked", no lock time; TI's Linux polls DLLRDY for up to 1000 us
     * (sdhci_am654_setup_dll()), U-Boot for up to 1 s; check: Linux on
     * the EVM with the eMMC in HS200: time the DLLRDY poll in
     * sdhci_am654_setup_dll() with ktime_get() around
     * regmap_read_poll_timeout()
     */
    if (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) < s->dll_start + s->dll_lock_ns) {
        return false;
    }
    if (!s->sdhci) {
        return true;
    }
    hz = sdhci_sdclk_hz(s->sdhci);
    /* HW-VERIFY(mmc): MMCSD0's PHY_STAT_1 DLLRDY (0x04F88130 bit 0) reads 1 (after the lock time above) while PHY_CTRL_1 ENDLL is 1 and SDCLK lies inside the range PHY_CTRL_5 FRQSEL selects, and never locks outside that range; TI: register workbook sheet 161 lists the FRQSEL ranges (0: 170-200 MHz ... 4: 50-80 MHz ... 7: 200-225 MHz); the lock time and what DLLRDY reads with SDCLK outside the selected range are not stated (TI's sdhci_am654 polls DLLRDY for up to 1 s); check: Linux on the EVM with the eMMC in HS200 and the root file system elsewhere: `devmem2 0x04f88130 w` shows bit 0 set; then clear ENDLL (`devmem2 0x04f88100 w` with bit 1 off), write PHY_CTRL_5 0x04f88110 with FRQSEL (bits 10:8) = 4 (50-80 MHz) while SDCLK is 200 MHz, set ENDLL again and read 0x04f88130: the model is right if bit 0 stays 0 (this stops eMMC I/O until the interface is re-tuned) */
    return hz >= lo[f] * 1000000ULL && hz <= hi[f] * 1000000ULL;
}

static void ti_k3_sdhci_phy_update_rx(TIK3SdhciPhyState *s)
{
    bool dll = R(PHY_CTRL1) & PHY_CTRL1_ENDLL;
    unsigned itap = R(PHY_CTRL4) & PHY_CTRL4_ITAPDLYSEL;
    bool tap_used = dll;
    bool gated = false;

    if (ti_k3_sdhci_phy_has_dll(s)) {
        tap_used |= (R(PHY_CTRL5) & PHY_CTRL5_SELDLYRXCLK) &&
                    (R(PHY_CTRL4) & PHY_CTRL4_ITAPDLYENA);
        gated = R(PHY_CTRL4) & PHY_CTRL4_ITAPCHGWIN;
    }
    qemu_set_irq(s->rx_fail, gated ||
                 (tap_used && (s->itap_fail_mask & (1u << itap))));
}

/*
 * The host's path to the pads: MMCSD1's IO mux (PHY_CTRL_1 IOMUX_ENABLE
 * 1 takes the pads away from the controller) and, on MMCSD0, the BIST
 * (TRM 12.3.6.3.6.4 Table 12-289: with PHY_CTRL_6 BISTENABLE 1 the BIST
 * controller drives the DFE and overrides the host's data path signals;
 * 12.3.6.3.6.3: the host should be off during BIST).
 * HW-VERIFY(mmc): while MMCSD0's PHY_CTRL_6 BISTENABLE (0x04F88114 bit 31) is 1 the host's commands reach no card and end in Command Timeout, and the eMMC answers again once it is 0; TI: Table 12-289 says the BIST controller then overrides the host's data path signals to the DFE and that with BISTENABLE 0 the host's signals are connected, silent on what the host sees meanwhile; check: U-Boot on the EVM with the eMMC: `mw.l 0x04f88114 0x87000000` (BISTENABLE, DS mode), `mmc dev 0; mmc read 0x90000000 0 1` fails with a timeout if the model is right; `mw.l 0x04f88114 0` and the read works again
 */
static void ti_k3_sdhci_phy_update_pads(TIK3SdhciPhyState *s)
{
    bool iomux, bist;

    if (!s->table || !s->sdhci) {
        return;
    }
    iomux = s->iomux_gating && !s->has_dll &&
            (ti_k3_sdhci_phy_reg(s, PHY_CTRL1)->rw & PHY_CTRL1_IOMUX_ENABLE) &&
            (R(PHY_CTRL1) & PHY_CTRL1_IOMUX_ENABLE);
    bist = s->has_dll && (R(PHY_CTRL6) & PHY_CTRL6_BISTENABLE);
    sdhci_set_pads_off(s->sdhci, iomux || bist);
}

/* the SS's CTL_CFG registers drive the host's capabilities and presets */
static void ti_k3_sdhci_phy_push(TIK3SdhciPhyState *s)
{
    if (!s->table || !s->sdhci) {
        return;
    }
    /* HW-VERIFY(mmc): MMCSD0's Capabilities register (0x04F80040) reads 0x980004077CECC801: base clock C8h (200 MHz), timeout clock and slot type as the workbook's field rows and the SS CTL_CFG_2/3 resets give them, not the register row's own reset 0x980004077CECC460 (base clock C4h, 196 MHz); TI: register workbook sheets 160/161: the Capabilities register row's reset disagrees with its field rows (BASE_CLK_FREQ C8h) and with SS CTL_CFG_2 BASECLKFREQ (C8h); the clock tree (EMMC0_CLKSEL 0, MAIN PLL0 HSDIV2) gives 200 MHz; check: U-Boot prompt on the EVM: `md.l 0x04f80040 2`: the model is right if the words read 7cecc801 98000407 (bits 15:8 of the first = C8h); 7cecc460 means the register row is right and Linux would compute its dividers from 196 MHz */
    sdhci_set_capabilities(s->sdhci,
                           ((uint64_t)R(CTL_CFG_3) << 32) | R(CTL_CFG_2) |
                           CAP_64BIT_V3_V4,
                           ((uint64_t)(R(CTL_CFG_5) & 0xff) << 32) |
                           (R(CTL_CFG_4) & 0xffffff));
    for (unsigned i = 0; i <= (CTL_CFG_14 - CTL_CFG_6) / 4; i++) {
        sdhci_set_preset(s->sdhci, i, R(CTL_CFG_6 + 4 * i) & 0x1fff);
    }
    s->sdhci->tuning_count = R(CTL_CFG_1) >> CTL_CFG_1_TUNINGCOUNT_SHIFT & 0x3f;
    /* CQFMUL 15:12, CQFVAL 9:0 -> CQ_CAPABILITIES ITCFMUL, ITCFVAL */
    sdhci_set_cq_capabilities(s->sdhci, R(CTL_CFG_1) & 0xf3ff);
    if (s->cqhci) {
        ti_k3_regstub_set_bits(s->cqhci, CQ_CAPABILITIES, 0xf3ff,
                               R(CTL_CFG_1) & 0xf3ff);
    }
    ti_k3_sdhci_phy_update_pads(s);
}

static void ti_k3_sdhci_phy_bist(TIK3SdhciPhyState *s)
{
    unsigned mode = (R(PHY_CTRL6) >> 24) & 0xf;
    bool dll_mode = mode == 0 || mode == 2 || mode == 3 || mode == 5;
    bool locked = ti_k3_sdhci_phy_dll_locked(s);

    if (s->sdhci && !sdhci_sdclk_hz(s->sdhci)) {
        return;     /* the BIST runs on SDCLK: no clock, no end */
    }
    if (mode <= 1) {
        R(PHY_STAT2) = (mode == 0 && !locked) ? 0 : ~s->itap_fail_mask;
    } else {
        R(PHY_STAT2) = mode <= 7 && (!dll_mode || locked);
    }
    R(PHY_STAT1) |= PHY_STAT1_BISTDONE;
}

static void ti_k3_sdhci_phy_ti_write(TIK3SdhciPhyState *s, hwaddr addr,
                                     uint32_t old, uint32_t val)
{
    uint32_t rise = val & ~old;

    switch (addr) {
    case CTL_CFG_1 ... CTL_CFG_14:
        ti_k3_sdhci_phy_push(s);
        break;
    case PHY_CTRL1:
        if (!s->has_dll) {
            ti_k3_sdhci_phy_push(s);    /* IOMUX_ENABLE */
            break;
        }
        if (rise & PHY_CTRL1_ENDLL) {
            s->dll_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        }
        if (!(val & PHY_CTRL1_PDB)) {
            s->cal_running = false;
            R(PHY_STAT1) &= ~PHY_STAT1_CALDONE;
        } else if (((rise & PHY_CTRL1_PDB) && (val & PHY_CTRL1_EN_RTRIM)) ||
                   (rise & PHY_CTRL1_RETRIM)) {
            /*
             * HW-VERIFY(mmc): MMCSD0's IO calibration takes 2 us:
             * PHY_STAT_1 CALDONE (0x04F88130 bit 1) reads 0 until then
             * (and 0 again from a RETRIM until its end); TI: sheet 161
             * gives the bits, no time; TI's Linux polls CALDONE for at
             * most 20 us (sdhci_am654_init()); check: Linux on the EVM:
             * time the CALDONE poll in sdhci_am654_init() with
             * ktime_get() around regmap_read_poll_timeout()
             */
            R(PHY_STAT1) &= ~PHY_STAT1_CALDONE;
            s->cal_running = true;
            s->cal_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        }
        break;
    case PHY_CTRL5:
        if (s->has_dll && ((old ^ val) & 0x0707)) {
            /* FRQSEL or the DLL trim changed: the loop locks anew */
            s->dll_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        }
        break;
    case PHY_CTRL6:
        if ((old ^ val) & PHY_CTRL6_BISTENABLE) {
            ti_k3_sdhci_phy_update_pads(s);
        }
        if (!(val & PHY_CTRL6_BISTSTART)) {
            R(PHY_STAT1) &= ~PHY_STAT1_BISTDONE;
        } else if ((rise & PHY_CTRL6_BISTSTART) &&
                   (val & PHY_CTRL6_BISTENABLE)) {
            ti_k3_sdhci_phy_bist(s);
        }
        break;
    }
}

static uint64_t ti_k3_sdhci_phy_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(opaque);
    uint32_t val = s->regs[addr >> 2];

    if (s->table) {
        if (addr == PHY_STAT1 && s->has_dll) {
            if (s->cal_running && qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >=
                                  s->cal_start + s->calib_ns) {
                s->cal_running = false;
                R(PHY_STAT1) |= PHY_STAT1_CALDONE;
                val |= PHY_STAT1_CALDONE;
            }
            val &= ~PHY_STAT1_DLLRDY;
            val |= ti_k3_sdhci_phy_dll_locked(s) ? PHY_STAT1_DLLRDY : 0;
        } else if (addr == CTL_STAT_1 && s->sdhci) {
            val &= ~CTL_STAT_1_CMDIDLE;
            val |= sdhci_cmd_idle(s->sdhci) ? CTL_STAT_1_CMDIDLE : 0;
        }
        trace_ti_k3_sdhci_phy_read(s->path, addr, val);
        return val;
    }
    for (size_t i = 0; i < ARRAY_SIZE(sdhci_phy_status_bits); i++) {
        if (addr == sdhci_phy_status_bits[i].offset) {
            val |= sdhci_phy_status_bits[i].bits;
        }
    }
    trace_ti_k3_sdhci_phy_read(s->path, addr, val);
    return val;
}

static void ti_k3_sdhci_phy_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(opaque);
    uint32_t old = s->regs[addr >> 2];

    trace_ti_k3_sdhci_phy_write(s->path, addr, val);
    if (s->table) {
        const TIK3SdhciPhyReg *r = ti_k3_sdhci_phy_reg(s, addr);

        if (!r) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to reserved offset 0x%03"
                          HWADDR_PRIx "\n", s->path, addr);
            return;
        }
        val = (old & ~r->rw) | (val & r->rw);
        s->regs[addr >> 2] = val;
        ti_k3_sdhci_phy_ti_write(s, addr, old, val);
        if (addr == PHY_CTRL1 || addr == PHY_CTRL4 || addr == PHY_CTRL5) {
            ti_k3_sdhci_phy_update_rx(s);
        }
        return;
    }
    if (!test_and_set_bit(addr >> 2, s->logged)) {
        qemu_log_mask(LOG_UNIMP, "%s: %s: offset 0x%03" HWADDR_PRIx
                      " <- 0x%08" PRIx64 " (stored only, not modelled; "
                      "further writes to it are traced only)\n", __func__,
                      s->path, addr, val);
    }
    s->regs[addr >> 2] = val;
    if (addr == PHY_CTRL1 || addr == PHY_CTRL4) {
        ti_k3_sdhci_phy_update_rx(s);
    }
}

static const MemoryRegionOps ti_k3_sdhci_phy_ops = {
    .read = ti_k3_sdhci_phy_read,
    .write = ti_k3_sdhci_phy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ti_k3_sdhci_phy_reset(DeviceState *dev)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(dev);

    s->cal_running = false;
    s->cal_start = 0;
    s->dll_start = 0;
    memset(s->regs, 0, sizeof(s->regs));
    for (const TIK3SdhciPhyReg *r = s->table; r && r->off != 0xffff; r++) {
        s->regs[r->off >> 2] = r->reset;
    }
    ti_k3_sdhci_phy_push(s);
    ti_k3_sdhci_phy_update_rx(s);
}

static void ti_k3_sdhci_phy_init(Object *obj)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(obj);

    memory_region_init_io(&s->iomem, obj, &ti_k3_sdhci_phy_ops, s,
                          TYPE_TI_K3_SDHCI_PHY, TI_K3_SDHCI_PHY_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_out_named(DEVICE(obj), &s->rx_fail, "rx-fail", 1);
    /* settable after realize: the machine makes the CQHCI stub later */
    object_property_add_link(obj, "cqhci", TYPE_TI_K3_REGSTUB,
                             (Object **)&s->cqhci,
                             object_property_allow_set_link,
                             OBJ_PROP_LINK_STRONG);
}

static void ti_k3_sdhci_phy_realize(DeviceState *dev, Error **errp)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(dev);

    s->path = object_get_canonical_path(OBJECT(dev));
    for (int i = 0; s->ti_regs && i < ARRAY_SIZE(ti_k3_sdhci_phy_tables); i++) {
        if (!strcmp(s->ti_regs, ti_k3_sdhci_phy_tables[i].name)) {
            s->table = ti_k3_sdhci_phy_tables[i].regs;
        }
    }
    if (s->ti_regs && !s->table) {
        error_setg(errp, "ti-k3-sdhci-phy: unknown ti-regs '%s'", s->ti_regs);
        return;
    }
    if (s->table) {
        const TIK3SdhciPhyReg *r = ti_k3_sdhci_phy_reg(s, PHY_CTRL1);

        /* MMCSD0's PHY has the DLL and CALIO; MMCSD1's only IOMUX_ENABLE */
        s->has_dll = r && (r->rw & PHY_CTRL1_ENDLL);
    }
}

static void ti_k3_sdhci_phy_finalize(Object *obj)
{
    TIK3SdhciPhyState *s = TI_K3_SDHCI_PHY(obj);

    g_free(s->path);
}

static int ti_k3_sdhci_phy_post_load(void *opaque, int version_id)
{
    ti_k3_sdhci_phy_push(opaque);
    ti_k3_sdhci_phy_update_rx(opaque);
    return 0;
}

static bool ti_k3_sdhci_phy_timing_needed(void *opaque)
{
    TIK3SdhciPhyState *s = opaque;

    return s->table != NULL;
}

static const VMStateDescription vmstate_ti_k3_sdhci_phy_timing = {
    .name = TYPE_TI_K3_SDHCI_PHY "/timing",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_sdhci_phy_timing_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(cal_running, TIK3SdhciPhyState),
        VMSTATE_INT64(cal_start, TIK3SdhciPhyState),
        VMSTATE_INT64(dll_start, TIK3SdhciPhyState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_sdhci_phy = {
    .name = TYPE_TI_K3_SDHCI_PHY,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ti_k3_sdhci_phy_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3SdhciPhyState, TI_K3_SDHCI_PHY_SIZE / 4),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_sdhci_phy_timing,
        NULL
    },
};

static const Property ti_k3_sdhci_phy_properties[] = {
    DEFINE_PROP_UINT32("itap-fail-mask", TIK3SdhciPhyState, itap_fail_mask, 0),
    DEFINE_PROP_STRING("ti-regs", TIK3SdhciPhyState, ti_regs),
    /* J784S4: IO calibration and DLL lock times, virtual ns */
    DEFINE_PROP_BOOL("iomux-gating", TIK3SdhciPhyState, iomux_gating, true),
    DEFINE_PROP_UINT32("calib-ns", TIK3SdhciPhyState, calib_ns, 2000),
    DEFINE_PROP_UINT32("dll-lock-ns", TIK3SdhciPhyState, dll_lock_ns, 20000),
    /* J784S4: the host whose capabilities, presets and clock it sees */
    DEFINE_PROP_LINK("sdhci", TIK3SdhciPhyState, sdhci, TYPE_SYSBUS_SDHCI,
                     SDHCIState *),
};

static void ti_k3_sdhci_phy_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_sdhci_phy_reset);
    dc->realize = ti_k3_sdhci_phy_realize;
    dc->vmsd = &vmstate_ti_k3_sdhci_phy;
    device_class_set_props(dc, ti_k3_sdhci_phy_properties);
}

static const TypeInfo ti_k3_sdhci_phy_info = {
    .name = TYPE_TI_K3_SDHCI_PHY,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3SdhciPhyState),
    .instance_init = ti_k3_sdhci_phy_init,
    .instance_finalize = ti_k3_sdhci_phy_finalize,
    .class_init = ti_k3_sdhci_phy_class_init,
};

static void ti_k3_sdhci_phy_register_types(void)
{
    type_register_static(&ti_k3_sdhci_phy_info);
}

type_init(ti_k3_sdhci_phy_register_types)
