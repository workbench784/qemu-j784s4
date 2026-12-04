/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 PLL block (PLLFRACF2_SSMOD_16FFT, "PLL_CFG" in the J784S4 TRM)
 *
 * A block of 4 KiB PLL slots: MCU PLL_CFG at 0x40d00000 (MCU PLL0-2) and
 * MAIN PLL_CFG at 0x00680000 (MAIN PLL0-9, 12, 14, 16, 17, 19, 25-28) on
 * the J784S4. TI's R5 SPL programs them itself (U-Boot's clk-k3-pll.c);
 * on the A72s everything goes through TISCI, so nothing else uses them.
 *
 * Sources: TI J784S4 register workbook J784S4_Registers_Public_20250808
 * (SPRUJ52E companion), sheets PLL_CFG MCU and MAIN: offsets, fields and
 * reset values; TI U-Boot 11.02.18 drivers/clk/ti/clk-k3-pll.c: what the
 * driver writes and reads back; arch/arm/mach-k3/r5/j784s4/clk-data.c:
 * the PLLs and HSDIVs the SPL touches.
 *
 * Modelled, per PLL: PID and CFG (read-only, CFG per slot from the board:
 * PLL type FRACF, HSDIV_PRSNT); LOCKKEY0/1 (KICK0/KICK1): 0x68ef3490 then
 * 0xd172bc5a unlocks, KEY0 bit 0 reads the unlock status, any other key
 * locks again; CTRL, FREQ_CTRL0/1, DIV_CTRL, SS_CTRL, SS_SPREAD, CAL_CTRL
 * and the present HSDIV_CTRLn hold their writable fields, with the TRM's
 * reset values; writes to them while locked are dropped (guest error).
 * STAT.LOCK (TRM SPRUJ52E 5.4.8.4.1.2.2): high 128 FPFD cycles (FREF /
 * REF_DIV) after CTRL.PLL_EN is set, low while it is clear, and low again
 * for 128 cycles after a change of FREQ_CTRL0/1 or DIV_CTRL while the PLL
 * runs (the cycle slip a new multiplier or divider makes; property
 * "fref-hz", the board's HFOSC0). It is low too while the slot's
 * "ref-stopped" input is high (its reference clock has stopped, the
 * board's HFOSC0 for instance), and for 128 cycles after the reference
 * returns; while the reference is stopped the slot's "lockloss" output,
 * the PLL's lock-loss line to an ESM (5.4.8.4.1.2.2; J784S4 appendix:
 * PLLFRACF2_SSMOD_16FFTn_LOCKLOSS), is high if CTRL.PLL_EN is set.
 * CAL_STAT.CAL_LOCK reads CAL_CTRL.CAL_EN with PLL_EN in integer mode:
 * the calibration completes at once. In fractional mode (CTRL.DSM_EN)
 * there is no calibration (TRM 5.4.8.10.1.3.1, 5.4.8.4.2): CAL_LOCK
 * stays 0 and CAL_EN with DSM_EN is a guest error.
 * Turning a PLL on (CTRL.PLL_EN) with dividers outside TI's rules
 * (POST_DIV1 >= POST_DIV2, 1-7; REF_DIV 1-63; VCO 1500-3200 MHz) is a
 * guest error (ti_k3_pll_rules_check()).
 *
 * The DMSC model's clock engine reads these registers for its rates:
 * FREQ_CTRL0/1, DIV_CTRL, the HSDIV dividers, CTRL BYPASS_EN /
 * BYP_ON_LOCKLOSS / PLL_EN (bypass gives FREF) and HSDIV CLKOUT_EN /
 * RESET (ti-dmsc.c ti_dmsc_clk_node_div_hz()).
 * Spread spectrum (TRM SPRUJ52E 5.4.8.4.2, Table 5-46): the SSMOD runs
 * while SS_CTRL.BYPASS_EN and SS_CTRL.RESET are clear on a PLL that is
 * enabled, not bypassed and in fractional mode (CTRL.DSM_EN). Its mean
 * effect on the output rate is modelled (ti_k3_pll_ss_hz(): down spread,
 * DOWNSPREAD_EN, spans SPREAD * 0.2 % below the rate, so its mean is
 * SPREAD * 0.1 % below; center spread keeps the mean), and the triangle
 * around that mean at fm = fref / (4 * MOD_DIV) for a clock counted over
 * a window shorter than its period (ti_k3_pll_ss_dev_cycles(), the DCC's
 * counts read while it runs). Not modelled: the external wave table
 * (WAVE_SEL, WV_TBLE_MAXADDR), absent on these PLLs (CFG.SSM_WVTBL 0).
 * Limits (a stub for these, logged under -d unimp on the write that turns
 * each on): the calibration, HSDIV SYNC_DIS. U-Boot notes CAL_CTRL "does not readback the
 * written value"; the workbook (sheet 219 PLL_CFG_PLL0_CAL_CTRL) gives
 * every field R/W, reset 20000h, and TRM 5.4.8.4.1.2.6 says no more: here
 * it reads back, as R/W says (the driver only read-modify-writes it). An
 * absent slot or offset is LOG_UNIMP, read as zero.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-pll.h"

#define PLL_PID             0x00
#define PLL_CFG             0x08
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_CTRL            0x20
#define PLL_STAT            0x24
#define PLL_FREQ_CTRL0      0x30
#define PLL_FREQ_CTRL1      0x34
#define PLL_DIV_CTRL        0x38
#define PLL_SS_CTRL         0x40
#define PLL_SS_SPREAD       0x44
#define PLL_CAL_CTRL        0x60
#define PLL_CAL_STAT        0x64
#define PLL_HSDIV_CTRL0     0x80
#define PLL_HSDIV_CTRL15    0xbc

#define PLL_PID_VALUE       0x61801001
#define PLL_KICK0_VALUE     0x68ef3490
#define PLL_KICK1_VALUE     0xd172bc5a
#define PLL_KICK0_UNLOCKED  (1u << 0)
#define PLL_CTRL_PLL_EN     (1u << 15)
#define PLL_STAT_LOCK       (1u << 0)
#define PLL_CAL_EN          (1u << 31)
#define PLL_CAL_LOCK        (1u << 31)
#define PLL_CFG_HSDIV_SHIFT 16
#define PLL_SS_BYPASS_EN    (1u << 31)
#define PLL_SS_RESET        (1u << 15)
#define PLL_SS_DOWNSPREAD   (1u << 4)
#define PLL_SS_WAVE_SEL     (1u << 0)
#define PLL_SS_SPREAD_MASK  0x1f
#define PLL_SS_MOD_DIV(v)   (((v) >> 16) & 0xf)
#define PLL_CTRL_BYPASS_EN  (1u << 31)
#define PLL_CTRL_DSM_EN     (1u << 1)
#define PLL_CFG_SSM_WVTBL   (1u << 8)
#define PLL_HSDIV_SYNC_DIS  (1u << 8)

#define R(off)              ((off) / 4)

/* TRM 5.4.8.4.1.2.2: LOCK after 128 slip-free FPFD (FREF / REF_DIV) cycles */
#define PLL_LOCK_CYCLES     128

/* Writable fields (TRM), the rest reserved and read as zero. */
static uint32_t ti_k3_pll_wmask(hwaddr off)
{
    switch (off) {
    case PLL_CTRL:
        return 0x80018133;
    case PLL_FREQ_CTRL0:
        return 0x00000fff;
    case PLL_FREQ_CTRL1:
        return 0x00ffffff;
    case PLL_DIV_CTRL:
        return 0x0707003f;
    case PLL_SS_CTRL:       /* workbook sheet 220 l.121: 31, 25:18, 15, 4, 0 */
        return 0x83fc8011;
    case PLL_SS_SPREAD:     /* l.138: MOD_DIV 19:16, SPREAD 4:0 */
        return 0x000f001f;
    /* HW-VERIFY(clk): PLL_CFG CAL_CTRL (offset 60h) reads back what was written in its R/W fields (bits 31, 20, 18:16, 15, 11:0); TI: register workbook sheets 219/220 give every field R/W, reset 20000h; TI U-Boot clk-k3-pll.c comments (l.160, 171, 181) say the register "does not readback the written value" on hardware; check: on MAIN PLL14 (0x0068E000) or another PLL no running clock uses, unlock it (mw.l 0x0068E010 0x68EF3490; mw.l 0x0068E014 0xD172BC5A), mw.l 0x0068E060 0x000285A3 then md.l 0x0068E060 1: 0x000285A3 means the model (and the sheet) is right, 0x00020000 or another value means U-Boot's note is */
    case PLL_CAL_CTRL:      /* l.150: 31, 20, 18:16, 15, 11:0 */
        return 0x80178fff;
    default:
        if (off >= PLL_HSDIV_CTRL0 && off <= PLL_HSDIV_CTRL15) {
            return 0x8000817f;
        }
        return 0;
    }
}

static TIK3Pll *ti_k3_pll_slot(TIK3PllState *s, hwaddr addr, hwaddr *off,
                               uint32_t *cfg, bool write)
{
    unsigned n = addr / TI_K3_PLL_STRIDE;

    *off = addr % TI_K3_PLL_STRIDE;
    if (n >= s->num_cfg || !s->cfg[n]) {
        qemu_log_mask(LOG_UNIMP, "%s: %s of absent PLL slot %u offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_PLL,
                      write ? "write" : "read", n, *off);
        return NULL;
    }
    *cfg = s->cfg[n];
    return &s->pll[n];
}

static bool ti_k3_pll_hsdiv_present(uint32_t cfg, hwaddr off)
{
    unsigned i = (off - PLL_HSDIV_CTRL0) / 4;

    return cfg & (1u << (PLL_CFG_HSDIV_SHIFT + i));
}

/*
 * The end of a lock window changes what the PLL drives (TRM SPRUJ52E
 * 5.4.8.4.1.2.2: with CTRL.BYP_ON_LOCKLOSS the outputs carry FREF until
 * the PLL has locked), so the clock tree is told (notify) when the
 * earliest pending window ends.
 */
static void ti_k3_pll_lock_timer_arm(TIK3PllState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t next = INT64_MAX;

    if (!s->lock_timer) {
        return;
    }
    for (unsigned n = 0; n < TI_K3_PLL_MAX; n++) {
        if (s->pll[n].lock_at > now && s->pll[n].lock_at < next) {
            next = s->pll[n].lock_at;
        }
    }
    if (next == INT64_MAX) {
        timer_del(s->lock_timer);
    } else {
        timer_mod(s->lock_timer, next);
    }
}

static void ti_k3_pll_lock_timer_cb(void *opaque)
{
    TIK3PllState *s = opaque;

    ti_k3_pll_lock_timer_arm(s);
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

/* HW-VERIFY(clk): STAT.LOCK rises exactly 128 FPFD cycles (128 x REF_DIV / FREF, 6.7 us at 19.2 MHz and REF_DIV 1) after CTRL.PLL_EN is set, and a write that changes FREQ_CTRL0, FREQ_CTRL1 or DIV_CTRL while PLL_EN is set drops it for another 128 cycles; FREF is taken as the board's HFOSC0 whatever MAIN_PLLn_CLKSEL / MCU_PLL_CLKSEL select; TI: TRM SPRUJ52E 5.4.8.4.1.2.2 gives only the detector (lock after 128 consecutive slip-free cycles, low on any slip), no analog settling time, and does not say that a divider change slips (the implementer's reading); check: on MAIN PLL14 (0x0068E000, unlocked: mw.l 0x0068E010 0x68EF3490; mw.l 0x0068E014 0xD172BC5A) from JTAG clear then set CTRL bit 15 (0x0068E020) and poll STAT 0x0068E024 with the R5's PMU cycle counter: the time to bit 0 = 1 against 6.7 us; then, locked, write FREQ_CTRL0 0x0068E030 to another valid M and poll again */
static void ti_k3_pll_relock(TIK3PllState *s, TIK3Pll *p)
{
    uint32_t ref_div = p->regs[R(PLL_DIV_CTRL)] & 0x3f;

    p->lock_at = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                 muldiv64(PLL_LOCK_CYCLES * MAX(ref_div, 1),
                          NANOSECONDS_PER_SECOND, MAX(s->fref_hz, 1));
    ti_k3_pll_lock_timer_arm(s);
}

/*
 * PLL @n is locked: enabled, its reference running, and the 128 FPFD
 * cycles since it was enabled, its dividers changed or its reference
 * returned are over.
 */
static bool ti_k3_pll_locked(TIK3PllState *s, unsigned n)
{
    return (s->pll[n].regs[R(PLL_CTRL)] & PLL_CTRL_PLL_EN) &&
           !(s->ref_stopped & (1u << n)) &&
           qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= s->pll[n].lock_at;
}

/*
 * The lock-loss line of PLL @n: high while the PLL is enabled and its
 * reference has stopped.
 */
/* HW-VERIFY(clk): a PLL's lock-loss line to the ESM (J784S4: MAIN PLL n to ESM0 level event n, MCU PLL n to MCU_ESM0 level event n) is high while CTRL.PLL_EN is 1 and the PLL's reference has stopped, low while the PLL is disabled (PLL_EN 0: no loss is reported for a PLL that is off, so an unused PLL raises no event) and low in the lock windows after enabling, after a divider change and after the reference returns (STAT.LOCK 0 there, no loss reported); TI: TRM SPRUJ52E 5.4.8.4.1.2.2 says only that the lock signal is routed to ESM for lock-loss reporting, the appendix names the line ..._LOCKLOSS; whether a disabled PLL or a PLL still locking reports a loss is not said; check: in U-Boot pick a MAIN PLL no running clock uses (MAIN PLL14: k3conf dump clock first), unlock it (mw.l 0x0068e010 0x68ef3490; mw.l 0x0068e014 0xd172bc5a), clear ESM0 event 14 (mw.l 0x00700404 0x4000) and read ESM0 RAW of events 0-31 (md.l 0x00700400 1): bit 14 clear with the PLL disabled means the model is right; then set CTRL bit 15 (0x0068e020) and clear it again: bit 14 still clear means no line pulses on enable/disable */
static void ti_k3_pll_lockloss_update(TIK3PllState *s, unsigned n)
{
    if (n < TI_K3_PLL_MAX) {
        qemu_set_irq(s->lockloss[n],
                     (s->pll[n].regs[R(PLL_CTRL)] & PLL_CTRL_PLL_EN) &&
                     (s->ref_stopped & (1u << n)));
    }
}

/*
 * "ref-stopped" input @n: PLL @n's reference clock stopped (1) or runs.
 * An enabled PLL whose reference returns locks again (ti_k3_pll_relock()).
 */
/* HW-VERIFY(clk): a PLL whose reference stops reads STAT.LOCK 0 at once and, once the reference toggles again (HFOSC0 back, or the MCU PLLs switched to CLK_12M_RC), locks again after 128 FPFD cycles of the board's HFOSC0, as after PLL_EN; TI: TRM SPRUJ52E 5.4.8.4.1.2.2 gives the detector (lock after 128 consecutive slip-free cycles, low on any slip) and 5.4.7.2 says the MCU PLLs relock on the RC oscillator, neither gives the time without a reference or the relock time; check: not safely testable on an EVM (needs HFOSC0 stopped: a signal generator on WKUP_OSC0_XI; switch it off and on while polling MAIN PLL14 STAT 0x0068e024 over JTAG with the R5's PMU cycle counter: about 6.7 us from the generator's return to bit 0 = 1) */
static void ti_k3_pll_ref_stopped(void *opaque, int n, int level)
{
    TIK3PllState *s = opaque;
    bool was;

    if (n < 0 || n >= TI_K3_PLL_MAX) {
        return;
    }
    was = s->ref_stopped & (1u << n);
    if (level) {
        s->ref_stopped |= 1u << n;
    } else {
        s->ref_stopped &= ~(1u << n);
        if (was && (s->pll[n].regs[R(PLL_CTRL)] & PLL_CTRL_PLL_EN)) {
            ti_k3_pll_relock(s, &s->pll[n]);
        }
    }
    ti_k3_pll_lockloss_update(s, n);
}

/*
 * The SSMOD modulates the PLL (TRM SPRUJ52E 5.4.8.4.2): SS_CTRL.BYPASS_EN
 * clear ("spread spectrum modulation is enabled") and SS_CTRL.RESET clear
 * (set: "the SSM modulator is in reset"), on a PLL that runs: CTRL.PLL_EN
 * set and CTRL.BYPASS_EN clear (in bypass the output is FREF, Table 5-45).
 */
/* HW-VERIFY(clk): the SSMOD modulates the output only while CTRL.DSM_EN (bit 1, fractional mode) is set; with DSM_EN clear the PLL runs at the unmodulated rate; TI: TRM SPRUJ52E 5.4.8.4.2 says the SSMOD works by changing FRAC and FBDIV and that calibration "cannot be enabled when the PLL is configured for fractional mode", hence SS needs fractional mode (the implementer's reading), the enable condition itself is not given; check: on MAIN PLL14 (0x0068E000, unlocked as above) with its output on a DCC (MAIN_DCC4 CLKSRC1 5) set SS_SPREAD 0x1001F, SS_CTRL 0x10 (down spread 3.1 %), measure with CTRL bit 1 set and clear: a count 3.1 % lower only with DSM_EN set means the model is right */
static bool ti_k3_pll_ss_on(const TIK3Pll *p)
{
    uint32_t ctrl = p->regs[R(PLL_CTRL)], ss = p->regs[R(PLL_SS_CTRL)];
    uint32_t sp = p->regs[R(PLL_SS_SPREAD)];

    return (ctrl & PLL_CTRL_PLL_EN) && !(ctrl & PLL_CTRL_BYPASS_EN) &&
           (ctrl & PLL_CTRL_DSM_EN) &&
           !(ss & (PLL_SS_BYPASS_EN | PLL_SS_RESET)) &&
           (sp & PLL_SS_SPREAD_MASK) && PLL_SS_MOD_DIV(sp);
}

/*
 * The settings TI's workbook (sheets 219/220 SS_CTRL, SS_SPREAD) and TRM
 * 5.4.8.4.2 rule out, logged as guest errors when the SSMOD is enabled
 * with them: SPREAD 0 ("reserved (don't use)"), MOD_DIV 0 ("supports
 * divide values of 1-15"), WAVE_SEL 1 on a PLL without the external wave
 * table (CFG.SSM_WVTBL 0: every J784S4 PLL) and SS with the calibration
 * ("cannot be enabled together").
 */
/* HW-VERIFY(clk): SS_SPREAD.SPREAD 0 or MOD_DIV 0 with the SSMOD enabled gives no modulation, and WAVE_SEL 1 without the external table gives the 128-point triangle; TI: workbook sheets 219/220 only call those values reserved or unsupported, TRM 5.4.8.4.2 silent on the result; check: on MAIN PLL14 with a DCC on its output (as above), SS_CTRL 0x10 with SS_SPREAD 0x10000 then 0x0001F: the count unchanged from the unmodulated one means the model is right; then SS_SPREAD 0x1001F with SS_CTRL 0x11: 3.1 % lower means the triangle is used */
static void ti_k3_pll_ss_check(const TIK3Pll *p, uint32_t cfg, hwaddr addr)
{
    uint32_t ss = p->regs[R(PLL_SS_CTRL)], sp = p->regs[R(PLL_SS_SPREAD)];

    if (ss & (PLL_SS_BYPASS_EN | PLL_SS_RESET)) {
        return;
    }
    if (!(sp & PLL_SS_SPREAD_MASK) || !PLL_SS_MOD_DIV(sp)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " SSMOD enabled "
                      "with SS_SPREAD 0x%x (SPREAD 0 is reserved, MOD_DIV "
                      "takes 1-15): no modulation\n", TYPE_TI_K3_PLL, addr,
                      sp);
    }
    if ((ss & PLL_SS_WAVE_SEL) && !(cfg & PLL_CFG_SSM_WVTBL)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " SS_CTRL "
                      "WAVE_SEL 1 without an external wave table "
                      "(CFG.SSM_WVTBL 0): triangle kept\n", TYPE_TI_K3_PLL,
                      addr);
    }
    if (p->regs[R(PLL_CAL_CTRL)] & PLL_CAL_EN) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " spread "
                      "spectrum and calibration enabled together (TRM "
                      "5.4.8.4.2: not allowed)\n", TYPE_TI_K3_PLL, addr);
    }
}

/*
 * The rules TI gives for a PLL's dividers, logged as guest errors on the
 * write that turns the PLL on (CTRL.PLL_EN 0 -> 1, the point of TRM Table
 * 5-55's sequence where the dividers must be right): POST_DIV1 and
 * POST_DIV2 take 1-7 and POST_DIV1 >= POST_DIV2 (TRM SPRUJ52E
 * 5.4.8.4.1.2.1 note; sheets 219/220 DIV_CTRL: 0 "reserved (do not
 * use)"), REF_DIV 1-63 (0 reserved), and the VCO, FOUTP = FREF / REF_DIV
 * x (FB_DIV_INT + FB_DIV_FRAC / 2^24) (Table 5-44, FRAC only with
 * CTRL.DSM_EN), within 1500-3200 MHz (Table 5-54, every PLL). FREF is
 * the board's HFOSC0 ("fref-hz"), as for the lock time (a MAIN PLL
 * moved to HFOSC1 or EXT_REFCLK1 is judged on HFOSC0 too). The rates are
 * still computed from what was written (ti-dmsc.c: a POST_DIV of 0 gives
 * 0 Hz).
 */
/* HW-VERIFY(clk): a PLL enabled with POST_DIV1 < POST_DIV2, a POST_DIV or REF_DIV of 0, or a VCO outside 1500-3200 MHz still runs at the rate its dividers give (FOUTPOSTDIV = FOUTP / (POST_DIV1 x POST_DIV2), 0 Hz for a divider of 0) and its LOCK still rises; TI: TRM SPRUJ52E 5.4.8.4.1.2.1 ("to ensure correct operation, POSTDIV1 must always be programmed to a value equal to or greater than POSTDIV2"), Table 5-54 (1500-3200 MHz) and sheets 219/220 (0 reserved) give the rules, not what the PLL does outside them; check: on MAIN PLL14 (0x0068E000, unlocked: mw.l 0x0068E010 0x68EF3490; mw.l 0x0068E014 0xD172BC5A) with an HSDIV5 output on a DCC, clear CTRL bit 15, write DIV_CTRL 0x0068E038 = 0x02010001 (POST_DIV2 2 > POST_DIV1 1), set bit 15 again, read STAT 0x0068E024 and count the output: LOCK 1 and FOUTP / 2 / (HSDIV + 1) mean the model is right */
static void ti_k3_pll_rules_check(TIK3PllState *s, const TIK3Pll *p,
                                  hwaddr addr)
{
    uint32_t div = p->regs[R(PLL_DIV_CTRL)];
    unsigned ref_div = div & 0x3f;
    unsigned pd1 = (div >> 16) & 7, pd2 = (div >> 24) & 7;
    uint64_t fb, vco;

    if (!pd1 || !pd2 || pd1 < pd2) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " PLL enabled "
                      "with POST_DIV1 %u, POST_DIV2 %u (TRM 5.4.8.4.1.2.1: "
                      "1-7, POST_DIV1 >= POST_DIV2)\n", TYPE_TI_K3_PLL,
                      addr, pd1, pd2);
    }
    if (!ref_div) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " PLL enabled "
                      "with REF_DIV 0 (reserved)\n", TYPE_TI_K3_PLL, addr);
        return;
    }
    fb = (uint64_t)(p->regs[R(PLL_FREQ_CTRL0)] & 0xfff) << 24;
    if (p->regs[R(PLL_CTRL)] & PLL_CTRL_DSM_EN) {
        fb += p->regs[R(PLL_FREQ_CTRL1)] & 0xffffff;
    }
    vco = muldiv64(fb, s->fref_hz, (uint32_t)ref_div << 24);
    if (vco < 1500000000ull || vco > 3200000000ull) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " PLL enabled "
                      "with its VCO at %" PRIu64 " Hz (TRM Table 5-54: "
                      "1500-3200 MHz)\n", TYPE_TI_K3_PLL, addr, vco);
    }
}

int64_t ti_k3_pll_ss_mean_ppb(TIK3PllState *s, unsigned slot)
{
    const TIK3Pll *p;
    uint32_t sp;

    if (slot >= s->num_cfg || !s->cfg[slot]) {
        return 0;
    }
    p = &s->pll[slot];
    if (!ti_k3_pll_ss_on(p) ||
        !(p->regs[R(PLL_SS_CTRL)] & PLL_SS_DOWNSPREAD)) {
        return 0;       /* off, or center spread: the mean is the rate */
    }
    sp = p->regs[R(PLL_SS_SPREAD)];
    /*
     * TRM 5.4.8.4.2: with DOWNSPREAD_EN "the frequency spread on the lower
     * side is twice the programmed value", none above: a triangle from
     * the rate down to rate * (1 - 2 * SPREAD * 0.1 %), mean SPREAD * 0.1 %
     * below the rate (1 % = 10 000 000 ppb).
     */
    return -(int64_t)(sp & PLL_SS_SPREAD_MASK) * 1000000;
}

uint64_t ti_k3_pll_ss_hz(TIK3PllState *s, unsigned slot, uint64_t hz)
{
    int64_t ppb = ti_k3_pll_ss_mean_ppb(s, slot);

    return ppb ? muldiv64(hz, 1000000000 + ppb, 1000000000) : hz;
}

/*
 * The integral over [0, r] of (1/2 - w), w the unit triangle rising from
 * 0 at r = 0 to 1 at r = 1/2 and back to 0 at r = 1: 0 at r = 0 and 1.
 */
static double ti_k3_pll_ss_tri_int(double r)
{
    return r <= 0.5 ? r / 2 - r * r : r * r - 1.5 * r + 0.5;
}

/* Where virtual time @t is in the triangle: [0, 1) */
static double ti_k3_pll_ss_phase(const TIK3Pll *p, uint64_t fref,
                                 uint64_t period, int64_t t)
{
    /*
     * (t - ss_t0) x FREF modulo the period 4 MOD_DIV x 10^9 (ns x Hz),
     * kept exact in integers (FREF under 150 MHz), so that windows of a
     * whole number of periods see the same phase at both ends.
     */
    uint64_t dt = t > p->ss_t0 ? t - p->ss_t0 : 0;

    return (double)((dt % period) * fref % period) / period;
}

/*
 * The SSMOD's 128-point triangle (TRM SPRUJ52E 5.4.8.4.2, Table 5-46,
 * SS_CTRL.WAVE_SEL 0; every J784S4 PLL has no external table) at fm =
 * FREF / (4 x MOD_DIV), over a span of 2 x SPREAD x 0.1 % of the rate:
 * from the rate down to rate x (1 - 2 x SPREAD x 0.1 %) with
 * DOWNSPREAD_EN, centred on the rate without. Either way the rate is
 * mean + rate x span x (1/2 - w(t)), w the unit triangle, so a clock
 * counted over [ta, tb] gives rate x span x (4 MOD_DIV / FREF) x
 * (I(tb) - I(ta)) cycles beyond the mean (I: ti_k3_pll_ss_tri_int()).
 */
/* HW-VERIFY(clk): the triangle starts at its top (the unmodulated rate for down spread) when the SSMOD starts (SS_CTRL BYPASS_EN and RESET cleared on a PLL running in fractional mode), its period is 4 x MOD_DIV FREF cycles of the board's HFOSC0 (not FREF / REF_DIV), center spread spans +-SPREAD x 0.1 %, and the 128 steps are taken as a straight line; TI: TRM 5.4.8.4.2 gives fm = FREF / (4 x MOD_DIV) and the spread depths, not the phase at start, the FREF meant, nor the step shape; check: on MAIN PLL14 (0x0068E000, unlocked, CTRL 0x8013, HSDIV0 0x8003, SS_SPREAD 0x000F001F) with MAIN_DCC4 (CLKSRC1 5) against CLK_12M_RC, clear SS_CTRL to 0x10 and start the DCC in the same store sequence; read COUNT1 after 0.625 us and after 1.875 us: the first above the mean-rate count by about rate x 6.2 % x 3.125 us x 0.06, the second below it by rate x 6.2 % x 3.125 us x 0.04, means the model is right */
double ti_k3_pll_ss_dev_cycles(TIK3PllState *s, unsigned slot, uint64_t hz,
                               int64_t ta, int64_t tb)
{
    const TIK3Pll *p;
    uint32_t sp;
    uint64_t period;
    double span;

    if (slot >= s->num_cfg || !s->cfg[slot] || !hz || !s->fref_hz) {
        return 0;
    }
    p = &s->pll[slot];
    if (!ti_k3_pll_ss_on(p)) {
        return 0;
    }
    sp = p->regs[R(PLL_SS_SPREAD)];
    period = 4ull * PLL_SS_MOD_DIV(sp) * NANOSECONDS_PER_SECOND;
    span = 2e-3 * (sp & PLL_SS_SPREAD_MASK);
    return (double)hz * span * 4 * PLL_SS_MOD_DIV(sp) / s->fref_hz *
           (ti_k3_pll_ss_tri_int(ti_k3_pll_ss_phase(p, s->fref_hz, period,
                                                    tb)) -
            ti_k3_pll_ss_tri_int(ti_k3_pll_ss_phase(p, s->fref_hz, period,
                                                    ta)));
}

static uint64_t ti_k3_pll_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3PllState *s = opaque;
    hwaddr off;
    uint32_t cfg;
    TIK3Pll *p = ti_k3_pll_slot(s, addr, &off, &cfg, false);

    if (!p) {
        return 0;
    }
    switch (off) {
    case PLL_PID:
        return PLL_PID_VALUE;
    case PLL_CFG:
        return cfg;
    case PLL_KICK0:
        return (p->regs[R(off)] & ~PLL_KICK0_UNLOCKED) |
               (p->unlocked ? PLL_KICK0_UNLOCKED : 0);
    case PLL_KICK1:
        return p->regs[R(off)];
    /* HW-VERIFY(clk): PLL_CFG STAT.LOCK (offset 24h of each PLL) reads 0 while CTRL.PLL_EN (bit 15) is 0 and 1 once PLL_EN is 1 and the lock window (ti_k3_pll_relock(): 128 FPFD cycles after enabling, a divider change or the reference's return) is over; the lock is lost only while the PLL's reference has stopped (the "ref-stopped" input: HFOSC0 stopped, TRM 5.4.7.2), never from another cycle slip; TI: not established in this pass (the model note docs/j784s4/blocks/clocks-reset-power/model.md says "STAT.LOCK follows PLL_EN at once (no lock time)"; TI U-Boot clk-k3-pll.c polls LOCK after enabling; lock loss: TRM 5.4.8.4.1.2.2); check: on a MAIN PLL no running clock uses (k3conf dump clock first; e.g. MAIN PLL14 at 0x0068E000), from U-Boot or JTAG unlock it (mw.l 0x0068E010 0x68EF3490; mw.l 0x0068E014 0xD172BC5A), clear then set bit 15 of CTRL 0x0068E020 and read STAT 0x0068E024 repeatedly: the model is right about the end state if bit 0 ends at 1; the reads that still show 0 give the lock time to set against ti_k3_pll_relock()'s */
    case PLL_STAT:
        return ti_k3_pll_locked(s, addr / TI_K3_PLL_STRIDE) ? PLL_STAT_LOCK
                                                             : 0;
    /* HW-VERIFY(clk): PLL_CFG CAL_STAT.CAL_LOCK reads 0 while CTRL.DSM_EN (fractional mode) is set, whatever CAL_EN; TI: 5.4.8.10.1.3.1 and 5.4.8.4.2 say calibration is not done ("cannot be enabled") in fractional mode, not what CAL_LOCK then reads; check: on MAIN PLL14 (0x0068E000, unlocked as below) with CTRL bit 1 set and CAL_CTRL 0x80120000, md.l 0x0068E064 1: bit 31 clear means the model is right */
    /* HW-VERIFY(clk): PLL_CFG CAL_STAT.CAL_LOCK (bit 31, offset 64h) reads 1 at once while CTRL.PLL_EN and CAL_CTRL.CAL_EN are set (integer mode); LOCK_CNT reads 0 and CAL_OUT reads 0 unless CAL_BYP; TI: sheet 219/220 call CAL_LOCK "reserved for future use", TRM 5.4.8.10.1.3.1 has the calibration sequence, no timing; check: at the U-Boot prompt after TI's R5 SPL locked the PLLs, md.l 0x00680064 1 (MAIN PLL0 CAL_STAT) and md.l 0x00680060 1 (CAL_CTRL): with CAL_CTRL bit 31 set the model expects CAL_STAT bit 31 set; note the CAL_OUT value (bits 11:0), which the model reads as 0 */
    case PLL_CAL_STAT:
        /*
         * CAL_OUT 11:0, sheets 219/220: with CAL_BYP 1 it mirrors CAL_IN
         * 11:0 (CAL_CTRL CAL_BYP 15, CAL_IN 11:0);
         * else the calibration's result, not modelled: 0.
         */
        return ((ti_k3_pll_locked(s, addr / TI_K3_PLL_STRIDE) &&
                 !(p->regs[R(PLL_CTRL)] & PLL_CTRL_DSM_EN) &&
                 (p->regs[R(PLL_CAL_CTRL)] & PLL_CAL_EN)) ? PLL_CAL_LOCK : 0) |
               ((p->regs[R(PLL_CAL_CTRL)] & (1u << 15)) ?
                p->regs[R(PLL_CAL_CTRL)] & 0xfff : 0);
    default:
        /* HW-VERIFY(clk): the HSDIV_CTRLk offset (80h + 4k) of an HSDIV a PLL does not have (CFG.HSDIV_PRSNT bit clear) reads 0 and ignores writes; TI: silent: the offsets are not in workbook sheets 219/220 for those PLLs (the test-writer's reading of "reserved"); check: MAIN PLL19 has HSDIV0-1 only on sheet 220: md.l 0x00693008 1 (CFG, bits 31:16 = HSDIV_PRSNT) then md.l 0x00693088 1 (HSDIV_CTRL2): expect 0; after the unlock (mw.l 0x00693010 0x68EF3490; mw.l 0x00693014 0xD172BC5A) mw.l 0x00693088 0x8003 and read again: still 0 (a bus abort instead would also be worth noting) */
        if (off >= PLL_HSDIV_CTRL0 && off <= PLL_HSDIV_CTRL15 &&
            !ti_k3_pll_hsdiv_present(cfg, off)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: read of absent HSDIV at 0x%"
                          HWADDR_PRIx "\n", TYPE_TI_K3_PLL, addr);
            return 0;
        }
        if (ti_k3_pll_wmask(off)) {
            return p->regs[R(off)];
        }
        qemu_log_mask(LOG_UNIMP, "%s: read of offset 0x%" HWADDR_PRIx "\n",
                      TYPE_TI_K3_PLL, addr);
        return 0;
    }
}

static void ti_k3_pll_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIK3PllState *s = opaque;
    hwaddr off;
    uint32_t cfg, mask, old;
    bool ss_was;
    TIK3Pll *p = ti_k3_pll_slot(s, addr, &off, &cfg, true);

    if (!p) {
        return;
    }
    switch (off) {
    case PLL_KICK0:
        p->regs[R(off)] = val & ~PLL_KICK0_UNLOCKED;
        p->kick0_ok = val == PLL_KICK0_VALUE;
        if (!p->kick0_ok) {
            p->unlocked = false;
        }
        return;
    case PLL_KICK1:
        p->regs[R(off)] = val;
        p->unlocked = p->kick0_ok && val == PLL_KICK1_VALUE;
        return;
    case PLL_PID:
    case PLL_CFG:
    case PLL_STAT:
    case PLL_CAL_STAT:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to read-only 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_PLL, addr);
        return;
    }
    mask = ti_k3_pll_wmask(off);
    if (!mask) {
        qemu_log_mask(LOG_UNIMP, "%s: write 0x%" PRIx64 " to offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_PLL, val, addr);
        return;
    }
    if (off >= PLL_HSDIV_CTRL0 && !ti_k3_pll_hsdiv_present(cfg, off)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to absent HSDIV at 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_PLL, addr);
        return;
    }
    if (!p->unlocked) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%" PRIx64 " to 0x%"
                      HWADDR_PRIx " while locked (no KICK0/KICK1), dropped\n",
                      TYPE_TI_K3_PLL, val, addr);
        return;
    }
    old = p->regs[R(off)];
    ss_was = ti_k3_pll_ss_on(p);
    p->regs[R(off)] = val & mask;
    if (!ss_was && ti_k3_pll_ss_on(p)) {
        p->ss_t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    if ((off == PLL_CTRL && (val & ~old & PLL_CTRL_PLL_EN)) ||
        ((off == PLL_FREQ_CTRL0 || off == PLL_FREQ_CTRL1 ||
          off == PLL_DIV_CTRL) && (val & mask) != old &&
         (p->regs[R(PLL_CTRL)] & PLL_CTRL_PLL_EN))) {
        ti_k3_pll_relock(s, p);
    }
    if (off == PLL_CTRL) {
        ti_k3_pll_lockloss_update(s, addr / TI_K3_PLL_STRIDE);
        if (val & ~old & PLL_CTRL_PLL_EN) {
            ti_k3_pll_rules_check(s, p, addr);
        }
    }
    if (off == PLL_SS_CTRL || off == PLL_SS_SPREAD || off == PLL_CTRL ||
        off == PLL_CAL_CTRL) {
        ti_k3_pll_ss_check(p, cfg, addr);
    }
    /*
     * The functions stored but not modelled, each logged on the write
     * that turns it on: the calibration (5.4.8.4.1.2.6: CAL_EN,
     * FAST_CAL, CAL_BYP; CAL_STAT LOCK_CNT reads 0, CAL_OUT CAL_IN with
     * CAL_BYP else 0, CAL_LOCK at once) and the HSDIV SYNC_DIS (Figure 5-19: output phase alignment).
     */
    if ((off == PLL_CAL_CTRL || off == PLL_CTRL) &&
        (p->regs[R(PLL_CAL_CTRL)] & PLL_CAL_EN) &&
        (p->regs[R(PLL_CTRL)] & PLL_CTRL_DSM_EN)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: 0x%" HWADDR_PRIx " calibration "
                      "(CAL_EN) in fractional mode (DSM_EN): not done, "
                      "CAL_LOCK stays 0 (TRM 5.4.8.10.1.3.1)\n",
                      TYPE_TI_K3_PLL, addr);
    }
    if (off == PLL_CAL_CTRL && (val & PLL_CAL_EN)) {
        qemu_log_mask(LOG_UNIMP, "%s: 0x%" HWADDR_PRIx " CAL_CTRL 0x%" PRIx64
                      ": calibration not modelled (CAL_LOCK at once, "
                      "LOCK_CNT and CAL_OUT read 0)\n", TYPE_TI_K3_PLL, addr,
                      val & mask);
    } else if (off >= PLL_HSDIV_CTRL0 && (val & PLL_HSDIV_SYNC_DIS)) {
        qemu_log_mask(LOG_UNIMP, "%s: 0x%" HWADDR_PRIx " HSDIV SYNC_DIS: "
                      "output phase alignment not modelled\n",
                      TYPE_TI_K3_PLL, addr);
    }
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

void ti_k3_pll_set_notify(TIK3PllState *s, void (*fn)(void *opaque),
                          void *opaque)
{
    s->notify = fn;
    s->notify_opaque = opaque;
}

uint32_t ti_k3_pll_get_reg(TIK3PllState *s, unsigned slot, hwaddr off)
{
    if (slot >= TI_K3_PLL_MAX || off >= TI_K3_PLL_NREGS * 4) {
        return 0;
    }
    if (off == PLL_STAT) {
        return ti_k3_pll_locked(s, slot) ? PLL_STAT_LOCK : 0;
    }
    return s->pll[slot].regs[R(off)];
}

void ti_k3_pll_set_reg(TIK3PllState *s, unsigned slot, hwaddr off,
                       uint32_t value, uint32_t mask)
{
    uint32_t *r;
    bool ss_was;

    if (slot >= TI_K3_PLL_MAX || off >= TI_K3_PLL_NREGS * 4) {
        return;
    }
    r = &s->pll[slot].regs[R(off)];
    ss_was = ti_k3_pll_ss_on(&s->pll[slot]);
    *r = (*r & ~mask) | (value & mask);
    if (!ss_was && ti_k3_pll_ss_on(&s->pll[slot])) {
        s->pll[slot].ss_t0 = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    if (off == PLL_CTRL) {
        ti_k3_pll_lockloss_update(s, slot);
    }
}

/*
 * A 64-bit access (an R5's STRD/LDRD, an A72's STP/LDP of two W
 * registers: one 8-byte access in QEMU) reaches the two 32-bit registers
 * at addr and addr + 4, the lower first, as in the CTRL_MMR
 * (ti-k3-ctrlmmr.c): LOCKKEY0 then LOCKKEY1 for an STRD of the keys.
 */
/* HW-VERIFY(clk): a 64-bit store to PLL_CFG (an R5 STRD, an A72 STP of two W registers) is taken as two 32-bit writes, the lower address (LOCKKEY0) first, with no bus error, and a 64-bit load returns the two registers; TI: TRM SPRUJ52E 5.4.8 and the workbook PLL_CFG sheets silent on access widths (32-bit registers only); U-Boot clk-k3-pll.c writes the keys with two writel; check: from the MCU R5F (CCS) strd r2, r3, [r0] with r0 = 0x40d00010 (MCU PLL0 LOCKKEY0), r2 = 0x68ef3490, r3 = 0xd172bc5a, then ldr of 0x40d00010: bit 0 set and no data abort means the model is right */
static const MemoryRegionOps ti_k3_pll_ops = {
    .read = ti_k3_pll_read,
    .write = ti_k3_pll_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

/* HW-VERIFY(clk): a warm reset that leaves a PLL's configuration (ti_k3_pll_keep_on_reset()) leaves the whole PLL_CFG slot as it was, its LOCKKEY0/1 unlock state included; TI: TRM SPRUJ52E 5.3.8 Table 5-32 says the PLLs are not reset by MCU_RESETz / RESET_REQz (only bypassed while the reset lasts) and that MCU_PORz (MCU PLLs) and PORz (MAIN PLLs) reset them; whether the KICK unlock state survives is not said; check: in U-Boot unlock MAIN PLL14 (mw.l 0x0068e010 0x68ef3490; mw.l 0x0068e014 0xd172bc5a) and set a recognisable HSDIV_CTRL0 divider (mw.l 0x0068e080 0x8005), then a MAIN warm reset (unlock WKUP partition 6: mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a; mw.l 0x43018174 0x00060000) and over JTAG read 0x0068e080 (0x8005 kept) and 0x0068e010 (bit 0: the unlock kept) */
void ti_k3_pll_keep_on_reset(TIK3PllState *s)
{
    s->keep_next_reset = true;
}

void ti_k3_pll_next_reset_cold(TIK3PllState *s)
{
    s->keep_next_reset = false;
}

static void ti_k3_pll_reset(DeviceState *dev)
{
    TIK3PllState *s = TI_K3_PLL(dev);

    if (s->keep_next_reset) {
        /* a warm reset: the PLLs run on (TRM SPRUJ52E 5.3.8) */
        s->keep_next_reset = false;
        return;
    }
    memset(s->pll, 0, sizeof(s->pll));
    ti_k3_pll_lock_timer_arm(s);    /* no lock window left */
    for (unsigned n = 0; n < TI_K3_PLL_MAX; n++) {
        uint32_t *r = s->pll[n].regs;

        r[R(PLL_CTRL)] = 0x80010011;
        r[R(PLL_FREQ_CTRL0)] = 0x10;
        r[R(PLL_DIV_CTRL)] = 0x01020001;
        r[R(PLL_SS_CTRL)] = 0x80000000;
        r[R(PLL_SS_SPREAD)] = 0x00010001;
        r[R(PLL_CAL_CTRL)] = 0x00020000;
    }
    /* "init-offsets"/"init-values": slot * 4 KiB + offset, its value. */
    for (unsigned i = 0; i < s->num_init_offsets && i < s->num_init_values;
         i++) {
        unsigned slot = s->init_offsets[i] / TI_K3_PLL_STRIDE;
        hwaddr off = s->init_offsets[i] % TI_K3_PLL_STRIDE;

        if (slot < TI_K3_PLL_MAX && off < TI_K3_PLL_NREGS * 4) {
            s->pll[slot].regs[R(off)] = s->init_values[i];
        }
    }
    /* ref_stopped is an input (the board's clock): a reset keeps it */
    for (unsigned n = 0; n < TI_K3_PLL_MAX; n++) {
        ti_k3_pll_lockloss_update(s, n);
    }
}

static void ti_k3_pll_realize(DeviceState *dev, Error **errp)
{
    TIK3PllState *s = TI_K3_PLL(dev);

    if (s->num_cfg == 0 || s->num_cfg > TI_K3_PLL_MAX) {
        error_setg(errp, "cfg must list 1 to %d PLL slots", TI_K3_PLL_MAX);
        return;
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_pll_ops, s,
                          TYPE_TI_K3_PLL, s->num_cfg * TI_K3_PLL_STRIDE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
    qdev_init_gpio_in_named(dev, ti_k3_pll_ref_stopped, "ref-stopped",
                            TI_K3_PLL_MAX);
    qdev_init_gpio_out_named(dev, s->lockloss, "lockloss", TI_K3_PLL_MAX);
    s->lock_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_pll_lock_timer_cb,
                                 s);
}

static int ti_k3_pll_post_load(void *opaque, int version_id)
{
    ti_k3_pll_lock_timer_arm(opaque);
    return 0;
}

static const VMStateDescription vmstate_ti_k3_pll_one = {
    .name = TYPE_TI_K3_PLL "/pll",
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3Pll, TI_K3_PLL_NREGS),
        VMSTATE_BOOL(kick0_ok, TIK3Pll),
        VMSTATE_BOOL(unlocked, TIK3Pll),
        VMSTATE_INT64(lock_at, TIK3Pll),
        VMSTATE_INT64(ss_t0, TIK3Pll),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_pll_ref_needed(void *opaque)
{
    return ((TIK3PllState *)opaque)->ref_stopped != 0;
}

static const VMStateDescription vmstate_ti_k3_pll_ref = {
    .name = TYPE_TI_K3_PLL "/ref-stopped",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_pll_ref_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ref_stopped, TIK3PllState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_pll = {
    .name = TYPE_TI_K3_PLL,
    .version_id = 3,
    .minimum_version_id = 3,
    .post_load = ti_k3_pll_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(pll, TIK3PllState, TI_K3_PLL_MAX, 3,
                             vmstate_ti_k3_pll_one, TIK3Pll),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_pll_ref,
        NULL
    },
};

static const Property ti_k3_pll_properties[] = {
    DEFINE_PROP_ARRAY("init-offsets", TIK3PllState, num_init_offsets,
                      init_offsets, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("init-values", TIK3PllState, num_init_values,
                      init_values, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("cfg", TIK3PllState, num_cfg, cfg, qdev_prop_uint32,
                      uint32_t),
    DEFINE_PROP_UINT32("fref-hz", TIK3PllState, fref_hz, 19200000),
};

static void ti_k3_pll_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_pll_reset);
    dc->realize = ti_k3_pll_realize;
    dc->vmsd = &vmstate_ti_k3_pll;
    dc->user_creatable = false;
    device_class_set_props(dc, ti_k3_pll_properties);
}

static const TypeInfo ti_k3_pll_types[] = {
    {
        .name = TYPE_TI_K3_PLL,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3PllState),
        .class_init = ti_k3_pll_class_init,
    },
};

DEFINE_TYPES(ti_k3_pll_types)
