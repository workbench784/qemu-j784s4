/*
 * TI K3 RTI: the digital windowed watchdog (DWWD) of the RTI module
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers, bits and reset values: TI's J784S4 TRM SPRUJ52E (revised
 *   September 2025), register spreadsheet J784S4_Registers_Public_20250808
 *   .xlsx, sheet 236_RTI0 (RTI0-7, 15-19, 28-33, MCU_RTI0-1). Behaviour:
 *   the TRM's section 12.9.2 "Windowed Watchdog Timer (WWDT)", pages
 *   2170-2176: texp = (DWDPRLD + 1) * 2^13 / RTI_FCLK; the key sequence
 *   0xE51A then 0xA35C reloads the counter's upper 12 bits from DWDPRLD
 *   and sets the lower 13; any other key is a violation; a service outside
 *   the open window (the last 100/50/25/12.5/6.25/3.125 % of the period)
 *   or no service is a violation; with the interrupt reaction "the
 *   watchdog counter continues to count down ... and wrap around. No
 *   second exception for a time out is generated"; DWDCTRL can be written
 *   once; DWDPRLD only while the watchdog is off.
 * - The J784S4 interrupt map, J784S4_Appendix_Public_20250628.xlsx, sheet
 *   "Interrupts (inputs)": RTI0-7's RTI_INTR_WWD_OUT_0 reach the A72 GIC
 *   (INTID 240-247); the other RTIs only the ESMs and the R5F/C7x cores.
 * - What software does: Linux v7.3 drivers/watchdog/rti_wdt.c, read as a
 *   reference only (nothing copied): probe reads RTIDWDCTRL; start writes
 *   DWDPRLD, RTIDWWDRXNCTRL 0xA (ti,j7-rti-wdt), RTIDWWDSIZECTRL 0x50 and
 *   the enable key; a ping writes the two keys.
 *
 * What is modelled
 * ----------------
 * RTIDWDCTRL (one write; 0xA98559DA starts the watchdog, which then can't
 * be stopped), RTIDWDPRLD, RTIWDSTATUS (write 1 clears; writing 1 to DWWD
 * clears all but AWDST), RTIWDKEY, RTIDWDCNTR (counts at clock-frequency),
 * RTIDWWDRXNCTRL and RTIDWWDSIZECTRL (a change while the window is open
 * takes effect at the next service, as the register description says).
 * Events: a wrong key sets KEYST and DWWD; a service before the window
 * opens sets START and DWWD (and doesn't reload the counter); expiry sets
 * DWDST, END (sheet 236: "effectively a copy of the DWD ST status flag")
 * and DWWD (sheet 236, WWDRXN: "serviced outside the time window ..., or
 * if the watchdog is not serviced at all"; TRM 12.9.2.2.3: "a failure to
 * service the watchdog in this time window" is a violation like the
 * others), then the counter wraps to 0x1FFFFFF and goes on, with no new
 * expiry event while a status flag is still set. The flags are reset by
 * the module reset like every other field (sheet 236: "Reset Source:
 * mod_g_rst_n" on each RTIWDSTATUS bit), so they do not outlive a reset
 * of the machine.
 * On each event, in either reaction, RTI_INTR_WWD pulses the ESM event
 * given by link "esm" and "esm-event" (TRM appendix, interrupt inputs:
 * ESM0 pulse events 685-703 for RTI32/33/15/0-7/28-31/16-19, MCU_ESM0
 * 104/105 for MCU_RTI0/1; TRM 12.9.2 Table 12-488 lists no reset output,
 * only this interrupt). That is the whole reaction, as on the board: the
 * flags stay readable, the counter goes on, and a reset follows only when
 * software has routed the event to the ESM's error pin (TI's R5 SPL does,
 * for 688-695) and the ESM chain reaches the PMIC.
 * Property "fallback-reset" (off by default) is a stand-in for that
 * set-up where no R5 SPL ran: when the ESM does not assert its pin for
 * the event, the model performs QEMU's watchdog action
 * (watchdog_perform_action(): "-action watchdog=" chooses, reset by
 * default); an RTI with no ESM link always does. The J784S4 boards turn it on for a direct Linux boot
 * (-kernel) and for tispl=, where QEMU stands in for the R5 SPL, so that
 * Linux's rti_wdt still reboots the machine; "-global
 * ti-k3-rti.fallback-reset=off" gives the board's bare behaviour there
 * too. It was on by default once: then a
 * violation on a bare machine reset it and cleared the very flags that
 * report the violation.
 * The same event pulses the interrupt line (GPIO out 0: the GIC, the R5F
 * VIMs or the C7x CLEC, as the SoC wires it), in either reaction: TRM
 * Table 12-488 types RTI_INTR_WWD_0 "Pulse". Clearing RTIWDSTATUS moves
 * no line. (Earlier versions of this model held the line as a level
 * until the flags cleared, and with reaction 0xA only.)
 *
 * The counter blocks (0x00-0x8c, 0xac-0xbc; TRM 12.9.2.2.1, sheet 236's
 * resets and per-field access from ti-k3-rti-regs.c.inc, reserved offsets
 * logged): RTIGCTRL CNT0EN/CNT1EN start UC0/FRC0 and UC1/FRC1 at RTI_FCLK
 * (prescale RTICPUCn + 1, 0: 2^32), gated like the DWD by the LPSC and the
 * clock; RTIUCn reads the value latched at the RTIFRCn read, RTICAUCn at
 * the RTICAFRCn read; writes preset the counters. Four compares on the FRC
 * RTICOMPCTRL selects set INT0-3 in RTIINTFLAG and add RTIUDCPx to
 * RTICOMPx; with auto-clear (RTIINTCLRENABLE) a match of RTICOMPxCLR
 * clears the flag and adds RTIUDCPx to it; an FRC wrap sets
 * OVL0INT/OVL1INT. TBEXT
 * hands FRC0 to the NTU input (tied low here: no edges), and the time-base
 * supervisor's missing-edge check in the RTITBLCOMP..RTITBHCOMP window of
 * UC0 clears TBEXT, sets TBINT and with INC steps FRC0; RTICPUC0 and the
 * TB compares ignore writes while TBEXT is set. Capture: GPIO in "capture"
 * (event sources 0 and 1; RTICAPCTRL picks one per block) copies FRCn and
 * UCn to RTICAFRCn / RTICAUCn. RTISETINT/RTICLEARINT are one enable mask.
 * TRM 5.5.31.1: periodic interrupts and DMA events are not supported on
 * this device, so the compare, overflow and TBINT flags drive no line and
 * no DMA request (the enables are stored); the counters are computed at
 * each access, no timer runs for them. (RTI_INTR_WWD of RTI28-33 and
 * MCU_RTI0/1 also reaches their R5F pair's VIMs, appendix.)
 *
 * Not modelled
 * ------------
 * The analog watchdog (AWDST), debug-mode counter stop (RTIGCTRL COS is
 * stored; QEMU has no debug halt of the SoC here), the 3-cycle key write
 * latency. The clock is clock input
 * "clk" (on the J784S4 the DMSC model's output for RTI_CLK, following
 * TISCI SET_CLOCK_PARENT / SET_FREQ; a change while counting keeps the
 * count); unconnected, the "clock-frequency" property.
 *
 * When the counter counts (TRM 12.9.2.2.4): only while the RTI's LPSC is
 * in Enable ("in any state other than Enable ... the RTI cannot count or
 * generate interrupts") and RTI_FCLK runs ("remains active ... as long as
 * the RTI_FCLK is kept active"). Link "psc" and property "lpsc" name the
 * LPSC (on the J784S4: TRM Tables 5-11 and 5-13; RTI0-7 share theirs with
 * A72 cores 0-7, RTI28-33 with the MAIN R5F cores); the model asks the PSC
 * (ti_k3_psc_module_state(), ti_k3_psc_domain_on()) at each edge of the
 * PSC's "lpsc-on" for it (GPIO in "lpsc-on"), at each register access and
 * at the enable. Leaving Enable, or a clock of 0 Hz, stops the counter
 * where it is; back in Enable at a non-zero clock it goes on from there.
 * No link: the counter counts whenever the clock runs. The module reset
 * an LPSC asserts in SwRstDisable is not modelled here (the registers
 * keep their values).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "hw/watchdog/ti-k3-rti.h"
#include "hw/misc/ti-k3-esm.h"
#include "hw/misc/ti-k3-psc.h"
#include "migration/vmstate.h"
#include "system/watchdog.h"
#include "trace.h"

#define A_RTIGCTRL          0x00
#define A_RTIDWDCTRL        0x90
#define A_RTIDWDPRLD        0x94
#define A_RTIWDSTATUS       0x98
#define A_RTIWDKEY          0x9c
#define A_RTIDWDCNTR        0xa0
#define A_RTIDWWDRXNCTRL    0xa4
#define A_RTIDWWDSIZECTRL   0xa8
#define A_RTIINTCLRENABLE   0xac
#define A_RTICOMP3CLR       0xbc

#define DWDCTRL_OFF         0x5312aced
#define DWDCTRL_ON          0xa98559da
#define DWDPRLD_MASK        0xfff
#define DWDPRLD_RESET       0xfff
/* HW-VERIFY(safety): RTIDWDCNTR reads 01FFFFFFh after reset and for as long as the watchdog is not enabled; TI: sheet 236 gives the reset 1FFFFFFh in its reset column but its field text says "The value of the DWDCNTR after a system reset is 0x002D_FFFF"; check: in U-Boot with the module of RTI0 on (TISCI device 348) and before anything enables the watchdog (RTIDWDCTRL 0x02200090 reads 5312ACED): md.l 0x022000a0 1: 01FFFFFF means the model is right, 002DFFFF the field text */
#define DWDCNTR_RESET       0x1ffffff
#define DWDCNTR_BITS        25
#define DWDCNTR_LOW_BITS    13
#define WDKEY_ARM           0xe51a
#define WDKEY_SERVICE       0xa35c
#define RXN_RESET           0x5
#define RXN_NMI             0xa
#define SIZE_RESET          0x5

#define ST_AWDST            (1u << 0)
#define ST_DWDST            (1u << 1)
#define ST_KEYST            (1u << 2)
#define ST_START            (1u << 3)
#define ST_END              (1u << 4)
#define ST_DWWD             (1u << 5)
#define ST_MASK             0x3fu
#define ST_EVENTS           (ST_DWDST | ST_KEYST | ST_START | ST_END | ST_DWWD)

#define GCTRL_CNTEN         0x3u

/* The window is the last 1/2^shift of the period. */
static unsigned rti_window_shift(uint32_t size)
{
    switch (size) {
    case 0x5:
        return 0;
    case 0x50:
        return 1;
    case 0x500:
        return 2;
    case 0x5000:
        return 3;
    case 0x50000:
        return 4;
    default:            /* 0x500000, and "any other value": 3.125 % */
        return 5;
    }
}

static uint64_t rti_period_ticks(uint32_t prld)
{
    return (uint64_t)(prld + 1) << DWDCNTR_LOW_BITS;
}

/* Ticks until the counter passes 0 (RTIDWDCNTR + 1). */
static uint64_t rti_ticks_left(TIK3RtiState *s)
{
    return MAX(ptimer_get_count(s->ptimer), 1);
}

/*
 * The 100 % window (RTIDWWDSIZECTRL 5h) has no start boundary: sheet 236
 * gives it "the same as the standard time-out digital watchdog", which
 * any correct key sequence reloads (TRM 12.9.2.2.2), so it is open also
 * after an expiry, while the counter runs on from its wrap at 01FFFFFFh:
 * the RTI_INTR_WWD handler's service reloads it (12.9.2.2.3).
 */
static bool rti_window_open(TIK3RtiState *s)
{
    unsigned shift = rti_window_shift(s->size_cur);
    uint64_t window = rti_period_ticks(s->prld_cur) >> shift;

    return !s->enabled || shift == 0 || rti_ticks_left(s) <= window;
}

static const char *rti_name(TIK3RtiState *s)
{
    return s->name;
}

/* HW-VERIFY(safety): RTI_INTR_WWD_0 is a pulse, one per violation or expiry event and in either reaction (RTIDWWDRXNCTRL 5h or Ah), on every line it drives (the A72 GIC for RTI0-7, INTID 240-247; the R5F VIMs for RTI28-33 and MCU_RTI0/1; the C7x CLEC for RTI16-19; the ESMs), so a GIC line configured level-sensitive does not keep it, and clearing RTIWDSTATUS moves no line; TI: TRM Table 12-488 types RTI_INTR_WWD_0 "Pulse" and the appendix wires it to ESM pulse inputs (ESM_PLS_EVENT), while sheet 236 RTIWDSTATUS DWWD says clearing the flags "will deassert the non-maskable interrupt" (taken as the RTI IP's own NMI, ahead of the pulse); check: in U-Boot, with ESM0 pin enables for 688-695 cleared (mw.l 0x007006b8 00ff0000): mw.l 0x022000a4 a; mw.l 0x02200094 0; mw.l 0x02200090 a98559da; after 1 s clear the pending bit of INTID 240 (GICD_ICPENDR7: mw.l 0x0180029c 00010000) and read GICD_ISPENDR7 (md.l 0x0180021c 1): clear while RTIWDSTATUS (0x02200098) still holds flags means a pulse (the model), set again a level held until the flags clear */
static void rti_pulse_irq(TIK3RtiState *s)
{
    qemu_irq_pulse(s->irq);
}

/* HW-VERIFY(safety): with RTIDWWDRXNCTRL = 5h (the reset value, "reset") a watchdog violation or expiry does the same as with Ah: RTI_INTR_WWD pulses its ESM event (ESM0 685-703, MCU_ESM0 104/105) and nothing else; no RTI resets the SoC by itself, a reset comes only through the ESM error pin and the PMIC; TI: sheet 236 WWDRXN: 5h "will cause a reset", Ah "will generate a non-maskable interrupt"; but TRM Table 12-488 lists no reset output of the RTI and the reset source tables (5-28, 5-29) no RTI; check: in U-Boot take RTI0-7's events off ESM0's pin (mw.l 0x007006b8 00ff0000), leave RTIDWWDRXNCTRL (0x022000A4) at 5, then mw.l 0x02200094 0; mw.l 0x02200090 a98559da and wait a second: the board keeps running and ESM0 RAW_21 (0x007006A0) bit 16 is set means the model is right; a reset means the RTI has its own reset path; side effect: RTI0 cannot be stopped again before a reset */
static void rti_event(TIK3RtiState *s, uint32_t bits)
{
    s->status |= bits;
    rti_pulse_irq(s);
    trace_ti_k3_rti_event(rti_name(s), s->status, s->rxn_cur);
    qemu_log_mask(LOG_GUEST_ERROR,
                  "%s: %s: watchdog %s (status 0x%" PRIx32 ")\n",
                  __func__, rti_name(s),
                  (bits & ST_DWDST) ? "expired" : "violation", s->status);
    /*
     * The board's path: RTI_INTR_WWD is an ESM pulse event; when the ESM
     * routes it to its error pin, the ESM chain and the PMIC decide (a
     * reset by the PMIC's ESM). Otherwise the board only raises the
     * interrupt; with "fallback-reset" on (the boards set it where no R5
     * SPL set the ESM up) the model performs QEMU's watchdog action.
     */
    if (s->esm &&
        ti_k3_esm_pulse_event(TI_K3_ESM(s->esm), s->esm_event)) {
        trace_ti_k3_rti_esm(rti_name(s), s->esm_event);
        return;
    }
    /*
     * HW-VERIFY(safety): a violation's only reaction on the SoC is
     * RTI_INTR_WWD (no reset by the RTI in either WWDRXN value); TI: Table
     * 12-488 lists only RTI_INTR_WWD, sheet 236 WWDRXN names a reset for
     * values other than Ah, Tables 5-28/5-29 list no RTI reset; check:
     * RTI0 0x02200000 with WWDRXN (0xA4) 5, enable, no service, ESM0 688
     * not pin-enabled: does the SoC reset at expiry
     */
    if (!s->esm || s->fallback_reset) {
        watchdog_perform_action();
    }
}

/* RTI_FCLK in Hz; 0: the clock is stopped */
static uint32_t rti_fclk_hz(TIK3RtiState *s)
{
    if (clock_has_source(s->clk)) {
        return clock_get_hz(s->clk);
    }
    return s->freq_hz;
}

/* HW-VERIFY(safety): the RTI's LPSC gates its counter only together with its power domain: it counts while MDSTAT.STATE is Enable (3) and the LPSC's power domain is on, and in Disable (2) the counter holds its value and goes on from it back in Enable; TI: TRM 12.9.2.2.4 "in any state other than Enable ... the RTI cannot count or generate interrupts"; whether the count is held or lost in Disable is silent; check: in U-Boot with RTI1 (0x02210000) on: mw.l 0x02210094 fff; mw.l 0x02210090 a98559da; md.l 0x022100a0 1; PSC0 MDCTL81 (0x00400B44) NEXT = 2 and PTCMD (0x00400120) bit of its PD, wait a second, MDCTL81 NEXT = 3 and GO again, md.l 0x022100a0 1: a value only a little below the first means held (the model), a value near 01FFFFFF (the reload) means it restarts */
static bool rti_lpsc_on(TIK3RtiState *s)
{
    TIK3PscState *p;

    if (!s->psc) {
        return true;
    }
    p = TI_K3_PSC(s->psc);
    return (ti_k3_psc_module_state(p, s->lpsc) & 0x1f) == 3 &&
           ti_k3_psc_domain_on(p, ti_k3_psc_lpsc_domain(p, s->lpsc));
}

/*
 * Call inside a transaction. The counter runs while the watchdog is
 * enabled, its LPSC is in Enable and RTI_FCLK is not 0 Hz (TRM
 * 12.9.2.2.4); otherwise it holds its count.
 */
static void rti_update_run(TIK3RtiState *s)
{
    bool run = s->enabled && rti_fclk_hz(s) && rti_lpsc_on(s);

    if (run != s->counting) {
        trace_ti_k3_rti_run(rti_name(s), run);
    }
    s->counting = run;
    if (run) {
        ptimer_run(s->ptimer, 1);
    } else {
        ptimer_stop(s->ptimer);
    }
}

/* Call inside a transaction. */
static void rti_load_counter(TIK3RtiState *s, uint64_t ticks)
{
    ptimer_set_limit(s->ptimer, ticks, 1);
    rti_update_run(s);
}

/* HW-VERIFY(safety): after an expiry RTIDWDCNTR wraps to 01FFFFFFh and counts on, and each later pass through zero raises no new event (no new ESM pulse) as long as any event flag is still set in RTIWDSTATUS, in either reaction; TI: TRM 12.9.2.2 (interrupt reaction): "the watchdog counter continues to count down ... and wrap around. No second exception for a time out is generated"; the wrap value, the reset reaction and the tie to the status flags are not given; check: after the expiry of the RTIDWWDRXNCTRL = 5h check above: read 0x022000A0 twice (counting down from near 01FFFFFF), clear the ESM0 raw bit (mw.l 0x007006a4 00010000) and wait more than 2^25 RTI clock cycles (1.75 s at 19.2 MHz): RAW_21 (0x007006A0) bit 16 stays 0 while RTIWDSTATUS (0x02200098) is non-zero means the model is right */
/* Called within the ptimer transaction. */
static void rti_expired(void *opaque)
{
    TIK3RtiState *s = opaque;
    bool pending = s->status & ST_EVENTS;

    /* The counter wraps around and goes on counting. */
    rti_load_counter(s, 1ULL << DWDCNTR_BITS);
    /*
     * HW-VERIFY(safety): expiry sets DWWD besides DWDST and END; TI: sheet
     * 236 WDSTATUS DWDST/END, WWDRXN also covers a watchdog never
     * serviced, no DWWD named for expiry; check: RTI0, PRLD 0, WWDRXN Ah,
     * enable (0x90 = A98559DAh), wait 1 ms, read WDSTATUS (0x98): 32h or
     * 12h
     */
    if (!pending) {
        rti_event(s, ST_DWDST | ST_END | ST_DWWD);
    }
}

static void rti_service(TIK3RtiState *s)
{
    trace_ti_k3_rti_service(rti_name(s), rti_ticks_left(s),
                            rti_period_ticks(s->prld_cur) >>
                            rti_window_shift(s->size_cur));
    /* HW-VERIFY(safety): a service (E51Ah then A35Ch) written before the window opens sets START and DWWD and does not reload the counter, which runs on to its expiry; TI: TRM 12.9.2.2.3 and sheet 236 WWDSIZECTRL say an early service is a violation; whether the counter is reloaded by it is not said; check: in U-Boot with ESM0 pin enables for 688-695 cleared: mw.l 0x022000a8 50 (50 % window); mw.l 0x02200090 a98559da; md.l 0x022000a0 1; mw.l 0x0220009c e51a; mw.l 0x0220009c a35c; md.l 0x022000a0 1; md.l 0x02200098 1: status 28h and a counter that went on down (not back at PRLD << 13 | 1FFFh) mean the model is right */
    if (!rti_window_open(s)) {
        rti_event(s, ST_START | ST_DWWD);
        return;
    }
    s->rxn_cur = s->rxn;
    s->size_cur = s->size;
    s->prld_cur = s->prld;
    ptimer_transaction_begin(s->ptimer);
    rti_load_counter(s, rti_period_ticks(s->prld_cur));
    ptimer_transaction_commit(s->ptimer);
}

static void rti_write_key(TIK3RtiState *s, uint32_t key)
{
    s->wdkey = key;
    if (!s->enabled) {
        return;
    }
    switch (key) {
    case WDKEY_ARM:
        s->key_armed = true;
        break;
    case WDKEY_SERVICE:
        if (s->key_armed) {
            s->key_armed = false;
            rti_service(s);
        }
        break;
    default:
        s->key_armed = false;
        rti_event(s, ST_KEYST | ST_DWWD);
        break;
    }
}

/*
 * The registers the DWD does not own: counter blocks, compare, capture,
 * interrupt set/clear/flag, INTCLRENABLE, COMPxCLR (sheet 236): the
 * sheet's reset and access per field; their behaviour is below.
 */
typedef struct {
    uint8_t off;
    uint32_t reset, rw, w1ts, w1tc;
    const char *name;
} RtiReg;

static const RtiReg rti_regs[] = {
#include "ti-k3-rti-regs.c.inc"
};

#define A_RTISETINT     0x80
#define A_RTICLEARINT   0x84

static const RtiReg *rti_reg(hwaddr addr)
{
    for (int i = 0; i < ARRAY_SIZE(rti_regs); i++) {
        if (rti_regs[i].off == addr) {
            return &rti_regs[i];
        }
    }
    return NULL;
}

static uint32_t *rti_plain(TIK3RtiState *s, hwaddr addr)
{
    if (addr == A_RTICLEARINT) {
        addr = A_RTISETINT;     /* one enable mask, set and clear views */
    }
    return addr < A_RTIDWDCTRL ? &s->plain[addr / 4]
                               : &s->plain_hi[(addr - A_RTIINTCLRENABLE) / 4];
}

#define A_RTITBCTRL         0x04
#define A_RTICAPCTRL        0x08
#define A_RTICOMPCTRL       0x0c
#define A_RTIFRC(b)         (0x10 + 0x20 * (b))
#define A_RTIUC(b)          (0x14 + 0x20 * (b))
#define A_RTICPUC(b)        (0x18 + 0x20 * (b))
#define A_RTICAFRC(b)       (0x20 + 0x20 * (b))
#define A_RTICAUC(b)        (0x24 + 0x20 * (b))
#define A_RTICOMP(x)        (0x50 + 8 * (x))
#define A_RTIUDCP(x)        (0x54 + 8 * (x))
#define A_RTITBLCOMP        0x70
#define A_RTITBHCOMP        0x74
#define A_RTIINTFLAG        0x88
#define A_RTICOMPCLR(x)     (0xb0 + 4 * (x))

#define RTI_COMPARES        4
#define TBCTRL_TBEXT        (1u << 0)
#define TBCTRL_INC          (1u << 1)
#define INTFLAG_TBINT       (1u << 16)
#define INTFLAG_OVL(b)      (1u << (17 + (b)))
#define INTCLRENABLE_OFF    0x5
#define RTI_NEVER           UINT64_MAX
#define RTI_2_32            (1ULL << 32)

/*
 * The counter blocks (TRM 12.9.2.2.1, sheet 236). Each RTI_FCLK tick the
 * up counter UCn counts; when it has reached RTICPUCn the next tick sets
 * it to 0 and increments FRCn (RTICPUCn + 1 ticks a step; RTICPUCn 0:
 * 2^32 ticks, the sheet's fFRC = RTICLK / 2^32). The compares follow the
 * FRC they select (RTICOMPCTRL). Nothing here runs on a timer: the state
 * is brought up to the current tick at each access (rti_cb_sync()), in
 * closed form, since on this SoC the compare, overflow and time-base
 * flags drive no line out of the RTI (TRM 5.5.31.1: "Periodic interrupt /
 * DMA events" are not supported; Table 12-488 lists RTI_INTR_WWD only).
 */
/* HW-VERIFY(rti): a preset RTIUCn above RTICPUCn counts up to FFFFFFFFh, wraps to 0 without a FRCn step and steps FRCn when it next passes RTICPUCn; with RTICPUCn 0 FRCn steps once per 2^32 ticks; TI: sheet 236 RTIUC0 counts up to its overflow first, RTICPUC0 fFRC0 = RTICLK / 2^32 for 0; the exact tick of the step after a preset is silent; check: RTI0 (0x02200000), mw.l 0x02200018 10; mw.l 0x02200014 fffffff0; mw.l 0x02200000 1; read 0x02200010 then 0x02200014 a few times: FRC0 stays 0 until UC0 has wrapped and reached 10h */
/* RTICPUCn as the prescaler counts it: 0 is a 2^32 tick step */
static uint32_t rti_cpuc(TIK3RtiState *s, int b)
{
    uint32_t cpuc = *rti_plain(s, A_RTICPUC(b));

    return cpuc ? cpuc : UINT32_MAX;
}

/* Ticks until an up counter at uc reads target; RTI_NEVER: it never does */
static uint64_t rti_uc_ticks_to(uint32_t uc, uint32_t cpuc, uint32_t target)
{
    if (uc <= cpuc) {
        if (target > cpuc) {
            return RTI_NEVER;
        }
        return target >= uc ? target - uc
                            : (uint64_t)cpuc - uc + 1 + target;
    }
    /* preset above RTICPUCn: on up to FFFFFFFFh, then from 0 */
    if (target >= uc) {
        return target - uc;
    }
    if (target <= cpuc) {
        return RTI_2_32 - uc + target;
    }
    return RTI_NEVER;
}

/* The up counter k ticks on; *incs: the FRC steps it makes on the way */
static uint32_t rti_uc_step(uint32_t uc, uint32_t cpuc, uint64_t k,
                            uint64_t *incs)
{
    uint64_t first = rti_uc_ticks_to(uc, cpuc, cpuc) + 1;
    uint64_t period = (uint64_t)cpuc + 1;

    if (k < first) {
        *incs = 0;
        return (uint32_t)(uc + k);
    }
    k -= first;
    *incs = 1 + k / period;
    return (uint32_t)(k % period);
}

/* FRC steps from a count of from until it reads to: 1 .. 2^32 */
static uint64_t rti_frc_steps_to(uint32_t from, uint32_t to)
{
    uint32_t d = to - from;

    return d ? d : RTI_2_32;
}

/* HW-VERIFY(rti): a compare matches when FRCn steps onto RTICOMPx (not when software writes a RTICOMPx equal to the FRCn it reads); the match sets INTx in RTIINTFLAG whatever RTISETINT enables and adds RTIUDCPx to RTICOMPx; with auto-clear on (RTIINTCLRENABLE field not 5h) FRCn stepping onto RTICOMPxCLR clears INTx in RTIINTFLAG and adds RTIUDCPx to RTICOMPxCLR (each compare register grows at its own match, as a PWM on the line needs); with auto-clear off RTICOMPxCLR is not compared and does not change; TI: TRM 12.9.2.2.1 "When the counter value matches the compare value, an interrupt is generated", "the interrupt line is cleared", "The compare clear value gets updated ... when the compare matches", Figure 12-550 "INT CLR ENABLE (Disable Compare)"; which match updates RTICOMPxCLR and the flag's tie to the enables are silent; check: RTI0 (0x02200000), mw.l 0x02200018 1f (CPUC0: 32 ticks a step); mw.l 0x02200050 10; mw.l 0x02200054 100; mw.l 0x022000b0 20; mw.l 0x022000ac 05050500; mw.l 0x02200000 1; then md.l 0x02200088 1 when FRC0 is past 10h and before 20h (1h) and past 20h (0h), md.l 0x02200050 1 and md.l 0x022000b0 1: 110h and 120h mean the model is right, 110h and 110h+ (CLR grown at the set match) not */
/* HW-VERIFY(rti): OVLnINT is set in RTIINTFLAG when FRCn steps from FFFFFFFFh to 0, and nothing else drives it; TI: sheet 236 RTIINTFLAG lists OVL0INT/OVL1INT without saying what sets them; check: RTI0: mw.l 0x02200010 fffffff0; mw.l 0x02200000 1; after a second md.l 0x02200088 1: bit 17 set */
/* FRCn steps k times: the compares on it, its overflow (TRM 12.9.2.2.1) */
static void rti_frc_advance(TIK3RtiState *s, int b, uint64_t k)
{
    uint32_t *flag = rti_plain(s, A_RTIINTFLAG);
    uint32_t compctrl = *rti_plain(s, A_RTICOMPCTRL);
    uint32_t frc = s->frc[b];

    if (!k) {
        return;
    }
    for (int x = 0; x < RTI_COMPARES; x++) {
        uint32_t *comp = rti_plain(s, A_RTICOMP(x));
        uint32_t *clr = rti_plain(s, A_RTICOMPCLR(x));
        uint32_t udcp = *rti_plain(s, A_RTIUDCP(x));
        uint32_t clren = (s->plain_hi[0] >> (8 * x)) & 0xf;
        uint64_t every = udcp ? udcp : RTI_2_32;
        uint64_t first = rti_frc_steps_to(frc, *comp);
        uint64_t last_set = 0, last_clr = 0;   /* steps of the last matches */

        if ((int)((compctrl >> (4 * x)) & 1) != b) {
            continue;
        }
        if (k >= first) {
            uint64_t m = 1 + (k - first) / every;

            last_set = first + (m - 1) * every;
            *comp += (uint32_t)(m * udcp);
        }
        first = rti_frc_steps_to(frc, *clr);
        if (clren != INTCLRENABLE_OFF && k >= first) {
            uint64_t m = 1 + (k - first) / every;

            last_clr = first + (m - 1) * every;
            *clr += (uint32_t)(m * udcp);
        }
        if (last_set && last_set >= last_clr) {
            *flag |= 1u << x;
        } else if (last_clr) {
            *flag &= ~(1u << x);
        }
    }
    if (k >= rti_frc_steps_to(frc, 0)) {
        *flag |= INTFLAG_OVL(b);
    }
    s->frc[b] = frc + (uint32_t)k;
}

/* HW-VERIFY(rti): the NTU inputs of every J784S4 RTI are tied low, so with TBEXT set FRC0 never steps from NTUx; the time-base supervisor finds the missing edge when UC0, having reached RTITBLCOMP, reaches RTITBHCOMP: it clears TBEXT, sets TBINT and, with INC, steps FRC0 once; UC0 goes on counting while TBEXT is set; TI: sheet 236 RTITBCTRL, RTITBLCOMP/RTITBHCOMP ("starts"/"stop monitoring the NTUx signal"), RTIINTFLAG TBINT; the NTU hook-up on this SoC is silent; check: RTI0: mw.l 0x02200018 ff; mw.l 0x02200070 f0; mw.l 0x02200074 10; mw.l 0x02200004 3; mw.l 0x02200000 1; after a millisecond md.l 0x02200004 1 reads 2 (TBEXT cleared), 0x02200088 bit 16 set, FRC0 (0x02200010) counting */
/* Counter block b on by n ticks of RTI_FCLK */
static void rti_block_advance(TIK3RtiState *s, int b, uint64_t n)
{
    uint32_t *tbctrl = rti_plain(s, A_RTITBCTRL);
    uint32_t cpuc = rti_cpuc(s, b);
    uint64_t incs;

    if (b == 0 && (*tbctrl & TBCTRL_TBEXT)) {
        uint32_t lo = *rti_plain(s, A_RTITBLCOMP);
        uint32_t hi = *rti_plain(s, A_RTITBHCOMP);
        uint64_t open = s->tb_open ? 0 : rti_uc_ticks_to(s->uc[0], cpuc, lo);
        uint64_t miss = RTI_NEVER;

        if (open != RTI_NEVER) {
            uint64_t rest = rti_uc_ticks_to(s->tb_open ? s->uc[0] : lo,
                                            cpuc, hi);

            if (rest != RTI_NEVER) {
                miss = open + rest;
            }
        }
        if (miss > n) {
            /* no edge from NTUx: FRC0 holds, UC0 counts */
            if (open <= n) {
                s->tb_open = true;
            }
            s->uc[0] = rti_uc_step(s->uc[0], cpuc, n, &incs);
            return;
        }
        s->uc[0] = rti_uc_step(s->uc[0], cpuc, miss, &incs);
        *tbctrl &= ~TBCTRL_TBEXT;
        s->tb_open = false;
        *rti_plain(s, A_RTIINTFLAG) |= INTFLAG_TBINT;
        if (*tbctrl & TBCTRL_INC) {
            rti_frc_advance(s, 0, 1);
        }
        n -= miss;
    }
    s->uc[b] = rti_uc_step(s->uc[b], cpuc, n, &incs);
    rti_frc_advance(s, b, incs);
}

/*
 * Bring the counter blocks up to now: the ticks of RTI_FCLK since the
 * tick base, for each block RTIGCTRL starts. They count only while the
 * LPSC is in Enable and RTI_FCLK runs (TRM 12.9.2.2.4: cb_hz is 0 then).
 */
static void rti_cb_sync(TIK3RtiState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t ticks, n;

    if (!s->cb_hz || now <= s->cb_ns) {
        return;
    }
    ticks = muldiv64(now - s->cb_ns, s->cb_hz, NANOSECONDS_PER_SECOND);
    n = ticks - s->cb_ticks;
    s->cb_ticks = ticks;
    if (!n) {
        return;
    }
    for (int b = 0; b < TI_K3_RTI_BLOCKS; b++) {
        if (s->plain[A_RTIGCTRL / 4] & (1u << b)) {
            rti_block_advance(s, b, n);
        }
    }
}

/* A new tick base, after a sync: RTIGCTRL, the clock or the LPSC changed */
static void rti_cb_rebase(TIK3RtiState *s)
{
    s->cb_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->cb_ticks = 0;
    s->cb_hz = rti_lpsc_on(s) ? rti_fclk_hz(s) : 0;
}

/* HW-VERIFY(rti): the two capture event sources of every J784S4 RTI are not connected (the model's GPIO in "capture" is left unwired by the board); a capture copies UCn and FRCn whether or not block n counts; TI: TRM 12.9.2.2.1 "The sources are coming from the interrupt manager"; the hook-up on this SoC and the disabled case are silent; check: RTI0 with block 0 counting: md.l 0x02200020 2 stays 0 whatever interrupts the SoC raises */
/* Capture event source n (TRM 12.9.2.2.1): the blocks RTICAPCTRL gives it */
static void rti_capture(void *opaque, int n, int level)
{
    TIK3RtiState *s = opaque;
    uint32_t capctrl = *rti_plain(s, A_RTICAPCTRL);

    if (!level) {
        return;
    }
    rti_cb_sync(s);
    for (int b = 0; b < TI_K3_RTI_BLOCKS; b++) {
        if ((int)((capctrl >> b) & 1) == n) {
            *rti_plain(s, A_RTICAFRC(b)) = s->frc[b];
            s->cauc[b] = s->uc[b];
        }
    }
}

/*
 * A read of a counter block register. RTIUCn and RTICAUCn read the value
 * latched by the last RTIFRCn / RTICAFRCn read (sheet 236: "only be
 * updated by a previous read of Free Running Counter 0"), a 64-bit view.
 */
static uint32_t rti_read_cb(TIK3RtiState *s, hwaddr addr)
{
    switch (addr) {
    case A_RTIFRC(0):
    case A_RTIFRC(1): {
        int b = addr == A_RTIFRC(1);

        *rti_plain(s, A_RTIUC(b)) = s->uc[b];
        return s->frc[b];
    }
    case A_RTICAFRC(0):
    case A_RTICAFRC(1): {
        int b = addr == A_RTICAFRC(1);

        *rti_plain(s, A_RTICAUC(b)) = s->cauc[b];
        break;
    }
    default:
        break;
    }
    return *rti_plain(s, addr);
}

/* HW-VERIFY(rti): a write of RTIUCn presets the counter and is what RTIUCn reads back until the next RTIFRCn read; TI: sheet 236 RTIUC0 "the counter can be preset by Writing to this register", the read view after a preset is silent; check: RTI0 stopped: mw.l 0x02200014 1234; md.l 0x02200014 1: 1234h */
static void rti_write_cb(TIK3RtiState *s, hwaddr addr, uint32_t val,
                         const RtiReg *r)
{
    uint32_t *reg = rti_plain(s, addr);
    bool tbext = *rti_plain(s, A_RTITBCTRL) & TBCTRL_TBEXT;

    switch (addr) {
    case A_RTICPUC(0):
    case A_RTITBLCOMP:
    case A_RTITBHCOMP:
        /* sheet 236: with TBEXT = 1 a write leaves the compare value */
        if (tbext) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: %s: 0x%" HWADDR_PRIx
                          " written with TBEXT set (ignored)\n",
                          __func__, rti_name(s), addr);
            return;
        }
        break;
    case A_RTITBCTRL:
        if ((val & TBCTRL_TBEXT) && !tbext) {
            s->uc[0] = 0;       /* sheet 236 TBEXT: setting it resets UC0 */
            s->tb_open = false;
        }
        break;
    default:
        break;
    }
    *reg = (*reg & ~r->rw) | (val & r->rw);
    *reg |= val & r->w1ts;
    *reg &= ~(val & r->w1tc);

    switch (addr) {
    case A_RTIGCTRL:
        rti_cb_rebase(s);
        break;
    case A_RTIFRC(0):
    case A_RTIFRC(1):
        s->frc[addr == A_RTIFRC(1)] = val;
        break;
    case A_RTIUC(0):
    case A_RTIUC(1):
        s->uc[addr == A_RTIUC(1)] = val;
        break;
    default:
        break;
    }
}

static uint64_t rti_read_reg(TIK3RtiState *s, hwaddr addr)
{
    switch (addr) {
    case A_RTIGCTRL ... A_RTIDWDCTRL - 4:
    case A_RTIINTCLRENABLE ... A_RTICOMP3CLR:
        if (!rti_reg(addr)) {
            break;      /* reserved */
        }
        return rti_read_cb(s, addr);
    case A_RTIDWDCTRL:
        return s->enabled ? DWDCTRL_ON : DWDCTRL_OFF;
    case A_RTIDWDPRLD:
        return s->prld;
    case A_RTIWDSTATUS:
        return s->status;
    case A_RTIWDKEY:
        return s->wdkey;
    case A_RTIDWDCNTR:
        if (!s->enabled) {
            return DWDCNTR_RESET;
        }
        return (rti_ticks_left(s) - 1) & DWDCNTR_RESET;
    case A_RTIDWWDRXNCTRL:
        return s->rxn;
    case A_RTIDWWDSIZECTRL:
        return s->size;
    default:
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad read offset 0x%" HWADDR_PRIx "\n",
                  __func__, addr);
    return 0;
}

/*
 * Before a register access while the LPSC reads off: the PSC brings an
 * LPSC that follows a core up to date (an A72 core QEMU's PSCI started:
 * ti-dmsc.c), and its "lpsc-on" edge restarts the counter.
 */
static void rti_refresh_lpsc(TIK3RtiState *s)
{
    if (s->psc && (s->enabled || (s->plain[0] & GCTRL_CNTEN)) &&
        !rti_lpsc_on(s)) {
        ti_k3_psc_refresh(TI_K3_PSC(s->psc));
    }
}

static uint64_t rti_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3RtiState *s = opaque;
    uint32_t val;

    rti_refresh_lpsc(s);
    rti_cb_sync(s);
    val = rti_read_reg(s, addr);

    trace_ti_k3_rti_read(rti_name(s), addr, val);
    return val;
}

static void rti_write(void *opaque, hwaddr addr, uint64_t val64,
                      unsigned size)
{
    TIK3RtiState *s = opaque;
    uint32_t val = val64;

    rti_refresh_lpsc(s);
    rti_cb_sync(s);
    trace_ti_k3_rti_write(rti_name(s), addr, val);

    switch (addr) {
    case A_RTIGCTRL ... A_RTIDWDCTRL - 4:
    case A_RTIINTCLRENABLE ... A_RTICOMP3CLR: {
        const RtiReg *r = rti_reg(addr);

        if (!r) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write of reserved offset 0x%"
                          HWADDR_PRIx "\n", __func__, addr);
            break;
        }
        rti_write_cb(s, addr, val, r);
        break;
    }
    case A_RTIDWDCTRL:
        if (s->dwdctrl_written) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "%s: RTIDWDCTRL written twice (ignored)\n",
                          __func__);
            break;
        }
        s->dwdctrl_written = true;
        if (val == DWDCTRL_ON) {
            s->enabled = true;
            s->key_armed = false;
            s->rxn_cur = s->rxn;
            s->size_cur = s->size;
            s->prld_cur = s->prld;
            ptimer_transaction_begin(s->ptimer);
            rti_load_counter(s, rti_period_ticks(s->prld_cur));
            ptimer_transaction_commit(s->ptimer);
        }
        break;
    case A_RTIDWDPRLD:
        if (s->enabled) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "%s: RTIDWDPRLD written while the watchdog "
                          "runs (ignored)\n", __func__);
            break;
        }
        s->prld = val & DWDPRLD_MASK;
        break;
    case A_RTIWDSTATUS:
        if (val & ST_DWWD) {
            s->status &= ST_AWDST;
        }
        s->status &= ~(val & ST_MASK);
        break;
    case A_RTIWDKEY:
        rti_write_key(s, val & 0xffff);
        break;
    case A_RTIDWDCNTR:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: RTIDWDCNTR is read-only\n",
                      __func__);
        break;
    /* HW-VERIFY(rti): a RTIDWWDSIZECTRL or RTIDWWDRXNCTRL write made while the service window is still closed takes effect at once (it can move the current period's window), one made while the window is open only at the next service; TI: sheet 236's notes on both registers say exactly this, while TRM 12.9.2.2.3 says any change "will only take effect after the next servicing of the DWWD"; the model follows the register notes; check: in U-Boot with ESM0 pin enables for 688-695 cleared (mw.l 0x007006b8 00ff0000): mw.l 0x02200094 fff; mw.l 0x022000a8 50; mw.l 0x02200090 a98559da (50 % window, 1.75 s at 19.2 MHz), at once mw.l 0x022000a8 500 (25 %), wait about 1 s (inside the 50 % window, before the 25 % one), mw.l 0x0220009c e51a; mw.l 0x0220009c a35c; md.l 0x02200098 1: 28h (START, DWWD) means the change took effect at once (the model), 0 that it waited for the service */
    case A_RTIDWWDRXNCTRL:
        s->rxn = val & 0xf;
        if (rti_window_open(s) && s->enabled) {
            break;      /* in effect at the next service */
        }
        s->rxn_cur = s->rxn;
        break;
    case A_RTIDWWDSIZECTRL:
        s->size = val;
        if (rti_window_open(s) && s->enabled) {
            break;      /* in effect at the next service */
        }
        s->size_cur = s->size;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: bad write offset 0x%" HWADDR_PRIx
                      " value 0x%" PRIx32 "\n", __func__, addr, val);
        break;
    }
    rti_refresh_lpsc(s);       /* the enable: the LPSC brought up to date */
}

static const MemoryRegionOps rti_ops = {
    .read = rti_read,
    .write = rti_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rti_reset_hold(Object *obj, ResetType type)
{
    TIK3RtiState *s = TI_K3_RTI(obj);

    ptimer_transaction_begin(s->ptimer);
    ptimer_stop(s->ptimer);
    ptimer_transaction_commit(s->ptimer);
    s->counting = false;
    s->dwdctrl_written = false;
    s->enabled = false;
    s->key_armed = false;
    s->nmi = false;
    s->prld = DWDPRLD_RESET;
    s->prld_cur = DWDPRLD_RESET;
    s->status = 0;
    s->wdkey = WDKEY_SERVICE;
    s->rxn = RXN_RESET;
    s->rxn_cur = RXN_RESET;
    s->size = SIZE_RESET;
    s->size_cur = SIZE_RESET;
    memset(s->plain, 0, sizeof(s->plain));
    memset(s->plain_hi, 0, sizeof(s->plain_hi));
    for (int i = 0; i < ARRAY_SIZE(rti_regs); i++) {
        *rti_plain(s, rti_regs[i].off) = rti_regs[i].reset;
    }
    memset(s->frc, 0, sizeof(s->frc));
    memset(s->uc, 0, sizeof(s->uc));
    memset(s->cauc, 0, sizeof(s->cauc));
    s->tb_open = false;
    s->cb_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->cb_ticks = 0;
    s->cb_hz = 0;           /* RTIGCTRL 0: nothing counts */
    qemu_irq_lower(s->irq);
}

/* HW-VERIFY(safety): a change of an RTI's clock source (WWDn_CLKSEL / MCU_RTIn_CLKSEL, or TISCI SET_CLOCK_PARENT) while its watchdog counts keeps RTIDWDCNTR and only changes the tick rate; TI: silent (sheet 76 gives the selects, TRM 12.9.2 nothing on switching the clock of a running watchdog); check: RTI0 enabled at its reset clock with RTIDWDPRLD FFFh: read 0x022000A0, unlock CTRL_MMR0 partition 2 (mw.l 0x00109008 68ef3490; mw.l 0x0010900c d172bc5a), mw.l 0x00108380 3 (WWD0_CLKSEL: the 32 kHz source), read 0x022000A0 again twice: the count continues from the old value at the slower rate means the model is right; side effect: RTI0 then expires after about 17 minutes */
/* HW-VERIFY(safety): a stopped RTI_FCLK (0 Hz: its source gated or not running) holds RTIDWDCNTR, and the count goes on from there when the clock runs again; TI: TRM 12.9.2.2.4 "remains active ... as long as the RTI_FCLK is kept active", silent on the count across a clock stop; check: RTI0 enabled with RTIDWDPRLD FFFh, read 0x022000A0, gate RTI_CLK (TISCI SET_CLOCK 348 clock 0 to UNREQ/AUTO with the device off), wait 2 s, restore the clock and read again: a count close to the first means the model is right */
/*
 * A new rate: the down counter goes on from its count at the new tick;
 * 0 Hz stops it where it is (TRM 12.9.2.2.4).
 */
static void rti_clk_update(void *opaque, ClockEvent event)
{
    TIK3RtiState *s = opaque;
    uint32_t hz = rti_fclk_hz(s);

    trace_ti_k3_rti_clk(rti_name(s), clock_get_hz(s->clk));
    rti_cb_sync(s);             /* up to now at the old rate */
    rti_cb_rebase(s);
    ptimer_transaction_begin(s->ptimer);
    if (hz) {
        ptimer_set_freq(s->ptimer, hz);
    }
    rti_update_run(s);
    ptimer_transaction_commit(s->ptimer);
}

/* An edge of the PSC's "lpsc-on" for the RTI's LPSC: ask the PSC */
static void rti_lpsc_edge(void *opaque, int n, int level)
{
    TIK3RtiState *s = opaque;

    rti_cb_sync(s);
    rti_cb_rebase(s);
    ptimer_transaction_begin(s->ptimer);
    rti_update_run(s);
    ptimer_transaction_commit(s->ptimer);
}

static void rti_init(Object *obj)
{
    TIK3RtiState *s = TI_K3_RTI(obj);

    s->clk = qdev_init_clock_in(DEVICE(obj), "clk", rti_clk_update, s,
                                ClockUpdate);

    memory_region_init_io(&s->iomem, obj, &rti_ops, s, TYPE_TI_K3_RTI,
                          TI_K3_RTI_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), rti_lpsc_edge, "lpsc-on", 1);
    /* the two capture event sources (TRM 12.9.2.2.1); unwired on J784S4 */
    qdev_init_gpio_in_named(DEVICE(obj), rti_capture, "capture",
                            TI_K3_RTI_BLOCKS);
}

static void rti_realize(DeviceState *dev, Error **errp)
{
    TIK3RtiState *s = TI_K3_RTI(dev);

    if (!clock_has_source(s->clk) && s->freq_hz == 0) {
        error_setg(errp, "%s: clock-frequency must be non-zero",
                   TYPE_TI_K3_RTI);
        return;
    }
    if (s->psc && s->lpsc >= ti_k3_psc_num_lpsc(TI_K3_PSC(s->psc))) {
        error_setg(errp, "%s: lpsc %u is not an LPSC of the psc",
                   TYPE_TI_K3_RTI, s->lpsc);
        return;
    }
    s->name = object_get_canonical_path_component(OBJECT(dev));
    if (!s->name) {
        s->name = TYPE_TI_K3_RTI;
    }
    /* Rounded down: exact at each tick; rti_ticks_left() keeps it >= 1. */
    s->ptimer = ptimer_init(rti_expired, s,
                            PTIMER_POLICY_TRIGGER_ONLY_ON_DECREMENT);
    ptimer_transaction_begin(s->ptimer);
    /* 0 Hz (a stopped clock): no rate until it runs; nothing counts */
    if (rti_fclk_hz(s)) {
        ptimer_set_freq(s->ptimer, rti_fclk_hz(s));
    }
    ptimer_transaction_commit(s->ptimer);
}

static int rti_post_load(void *opaque, int version_id)
{
    TIK3RtiState *s = opaque;

    /* the ptimer's own state says whether it runs */
    s->counting = s->enabled && rti_fclk_hz(s) && rti_lpsc_on(s);
    return 0;
}

static void rti_unrealize(DeviceState *dev)
{
    ptimer_free(TI_K3_RTI(dev)->ptimer);
}

static const VMStateDescription vmstate_rti = {
    .name = TYPE_TI_K3_RTI,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = rti_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_PTIMER(ptimer, TIK3RtiState),
        VMSTATE_BOOL(dwdctrl_written, TIK3RtiState),
        VMSTATE_BOOL(enabled, TIK3RtiState),
        VMSTATE_BOOL(key_armed, TIK3RtiState),
        VMSTATE_BOOL(nmi, TIK3RtiState),
        VMSTATE_UINT32(prld, TIK3RtiState),
        VMSTATE_UINT32(status, TIK3RtiState),
        VMSTATE_UINT32(wdkey, TIK3RtiState),
        VMSTATE_UINT32(rxn, TIK3RtiState),
        VMSTATE_UINT32(rxn_cur, TIK3RtiState),
        VMSTATE_UINT32(size, TIK3RtiState),
        VMSTATE_UINT32(size_cur, TIK3RtiState),
        VMSTATE_UINT32(prld_cur, TIK3RtiState),
        VMSTATE_UINT32_ARRAY(plain, TIK3RtiState, TI_K3_RTI_PLAIN_REGS),
        VMSTATE_UINT32_ARRAY(plain_hi, TIK3RtiState,
                             TI_K3_RTI_PLAIN_REGS_HI),
        VMSTATE_CLOCK_V(clk, TIK3RtiState, 2),
        VMSTATE_UINT32_ARRAY_V(frc, TIK3RtiState, TI_K3_RTI_BLOCKS, 3),
        VMSTATE_UINT32_ARRAY_V(uc, TIK3RtiState, TI_K3_RTI_BLOCKS, 3),
        VMSTATE_UINT32_ARRAY_V(cauc, TIK3RtiState, TI_K3_RTI_BLOCKS, 3),
        VMSTATE_BOOL_V(tb_open, TIK3RtiState, 3),
        VMSTATE_INT64_V(cb_ns, TIK3RtiState, 3),
        VMSTATE_UINT64_V(cb_ticks, TIK3RtiState, 3),
        VMSTATE_UINT32_V(cb_hz, TIK3RtiState, 3),
        VMSTATE_END_OF_LIST()
    }
};

static const Property rti_properties[] = {
    /*
     * RTI_FCLK in Hz. 32 kHz: the rate Linux runs J784S4's RTIs at, after
     * the dtb's assigned-clock-parents select WKUP_RCOSC_32K (TISCI clock
     * table, device 348 clock 0 parent 4: 32 000 Hz).
     */
    DEFINE_PROP_UINT32("clock-frequency", TIK3RtiState, freq_hz, 32000),
    DEFINE_PROP_LINK("esm", TIK3RtiState, esm, TYPE_TI_K3_ESM, Object *),
    DEFINE_PROP_UINT32("esm-event", TIK3RtiState, esm_event, 0),
    DEFINE_PROP_BOOL("fallback-reset", TIK3RtiState, fallback_reset, false),
    /* The LPSC that gates the counter (TRM 12.9.2.2.4); no link: none */
    DEFINE_PROP_LINK("psc", TIK3RtiState, psc, TYPE_TI_K3_PSC, Object *),
    DEFINE_PROP_UINT32("lpsc", TIK3RtiState, lpsc, 0),
};

static void rti_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 RTI digital windowed watchdog";
    dc->realize = rti_realize;
    dc->unrealize = rti_unrealize;
    dc->vmsd = &vmstate_rti;
    rc->phases.hold = rti_reset_hold;
    device_class_set_props(dc, rti_properties);
    set_bit(DEVICE_CATEGORY_WATCHDOG, dc->categories);
}

static const TypeInfo rti_types[] = {
    {
        .name = TYPE_TI_K3_RTI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3RtiState),
        .instance_init = rti_init,
        .class_init = rti_class_init,
    },
};

DEFINE_TYPES(rti_types)
