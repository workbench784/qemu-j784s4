/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 power/sleep controller (PSC)
 *
 * J784S4: WKUP PSC0 at 0x42000000 (2 power domains, 22 LPSCs), MAIN PSC0
 * at 0x00400000 (43 domains, 128 LPSCs) and BOLTON_PSC0 at 0x00420000
 * (TI U-Boot's psc 1: 8 domains, 27 LPSCs). TI's R5 SPL drives them
 * itself (drivers/power/domain/ti-power-domain.c); on the A72s power goes
 * through TISCI, and the DMSC model drives them as TI's firmware does
 * (ti_k3_psc_set_module(), ti_k3_psc_set_domain(): SET_DEVICE and
 * SET_DEVICE_RESETS, hw/misc/ti-dmsc.c) and reads them back for
 * GET_DEVICE; the notify callback tells it of every GO.
 *
 * Sources: TI J784S4 register workbook J784S4_Registers_Public_20250808
 * (SPRUJ52E companion), "psc" sheets: offsets, fields, reset values (all
 * 0, PID 0x44820200), MDCFG.PWRDOM bits 20:16; TRM SPRUJ52E section
 * 5.2.2, Tables 5-11 (PSC0, the MAIN one), 5-12 (BOLTON_PSC0) and 5-13
 * (WKUP_PSC0): the power domain of each LPSC, given to each instance as
 * property "lpsc-pd" (TI U-Boot's r5/j784s4/dev-data.c agrees for every
 * LPSC it lists); TI U-Boot 11.02.18 ti-power-domain.c (PTCMD GO,
 * PTSTAT polled clear, PDCTL.NEXT, MDCTL.NEXT, MDSTAT busy bits 5:4
 * polled clear).
 *
 * Modelled: PID; PDCTL and MDCTL hold their writable fields; a PTCMD GO
 * completes at once: each domain whose bit is set takes PDCTL.NEXT into
 * PDSTAT.STATE (PORZ and PORDONE set when on), and each LPSC of those
 * domains (only those) takes MDCTL.NEXT into MDSTAT.STATE, never busy,
 * with MRSTDONE and LRSTDONE set, MRSTZ set from DISABLE up, MCKOUT set
 * in ENABLE, LRSTZ from MDCTL. PTSTAT reads 0 (no transition in flight)
 * but while an LPSC waits for the clock stop acknowledge of its modules
 * (the clock stop handshake, see ti_k3_psc_cs_hold(): wired for the
 * modules the SoC connects with ti_k3_psc_clkstop_connect()).
 * MDCFG_j reads its LPSC's domain in PWRDOM, the other fields 0 (the
 * sheet's reset; their per-LPSC constants are not given). PWRDOM is 5
 * bits on the sheet (31:21 reserved) while MAIN PSC0 has domains 32-42;
 * how silicon encodes those is not in TI's documents we hold (workbook
 * sheet 222 and TRM 5.2 searched): the model gives the low 5 bits (a
 * choice). GPIO out "lpsc-on"[n] is 1 while LPSC n is in ENABLE
 * (MDSTAT.STATE 3); LRSTZ is not part of it (TI's U-Boot never writes
 * it). MDCTL and MDSTAT reset to 0, as the workbook's MAIN and WKUP psc
 * sheets give (PSC_MDCTL_j, PSC_MDSTAT_j 0h; LRSTZ 0h, local reset
 * asserted). A reset lowers every "lpsc-on" output. GPIO out
 * "lpsc-rst"[n] pulses when a GO takes LPSC n from a state with its
 * module reset released (MDSTAT.MRSTZ 1: Disable, Enable) to SwRstDisable
 * or SyncReset (MDSTAT.MRSTZ 0, the module reset asserted):
 * a receiver resets the module's device. Not on a PSC reset (the
 * machine's reset resets the devices). GPIO out
 * "lpsc-mrst"[n] is the same module reset as a level: raised when a GO takes
 * the LPSC from a state out of reset (Disable, Enable) into SwRstDisable
 * or SyncReset, lowered when it leaves them (sheet 221 MDSTAT.MRSTZ:
 * "Module reset actual status ... 0 = asserted"); the SoC resets the
 * device behind the LPSC on the rising edge. Not driven by a machine
 * reset (every device is reset then anyway).
 *
 * Reset: every domain and LPSC off but those the SoC names on: domain 0
 * and LPSC 0 ("alwayson"), the boot core's LPSC ("boot-lpsc"), domains
 * that cannot be disabled ("pd-on") and, when QEMU stands in for the boot
 * flow, the LPSCs it leaves in Enable ("on-lpsc").
 *
 * MDCTL.NEXT takes the six key states of sheet 6/221/222 MDSTAT.STATE:
 * 0 SwRstDisable, 1 SyncReset, 2 Disable, 3 Enable, 4 AutoSleep, 5
 * AutoWake; any other value is forced to SwRstDisable (MDCTL.NEXT: the
 * hardware turns a reserved value into SwRstDisable).
 *
 * Global, error and interrupt registers (workbook sheets 6, 222, 223;
 * TI's PSC user guide SPRUEN8A, TMS320C642x, section 2.6, for the same
 * PSC's interrupt scheme): GBLCTL (IO_ANA_CTL read-only), GBLSTAT,
 * RAILSTAT, PDCFG_j and MDCFG_j are read-only, writes ignored. INTEVAL,
 * PTCMD and the clear registers MERRCR_j, PERRCR_j, EPCCR_j have no
 * storage and read 0. MERRPR_j (one bit per LPSC), PERRPR_j and EPCPR_j
 * (one bit per domain) are the pending bits; a 1 written to the same bit
 * of the clear register clears one. Their only sources are IcePick
 * emulation events (SPRUEN8A 2.6.1: emulation alters a module's state or
 * local reset; MDSTAT EMUIHB/EMURST, PDSTAT EMUIHB) and a power-bad
 * domain (PDSTAT.PWRBAD), none of which QEMU has: they stay 0. The
 * combined PSC interrupt is GPIO out "psc-int", pulsed by INTEVAL:
 * GOSET, EPCSET, ERRSET force it; ALLEV re-evaluates it (pulse when any
 * pending bit is set), ERREV the error bits, EPCEV the EPC bits.
 * No J784S4 interrupt map lists a PSC interrupt (TRM SPRUJ52E searched),
 * so the SoC leaves "psc-int" unconnected. PDCFG_j.ALWAYSON is 1 for
 * domain 0 of an "alwayson" PSC, the other PDCFG fields 0.
 *
 * Limits: an LPSC moves whatever its domain's state (no check that the
 * domain is on); no clock reaches any QEMU device, a module reset only
 * the ones the SoC wires to "lpsc-rst" or "lpsc-mrst" (the pulse or the
 * rising edge resets the device; the
 * device is not held unreachable while the reset stays asserted);
 * AutoSleep and AutoWake are reported in MDSTAT but the SoC's consumers
 * ("lpsc-on", the psc-gate, the DMSC) count only Enable as on; no
 * emulation, so no error ever pends; no rail sequencing (RAILCTL and
 * RAILSEL are stored, RAILSTAT reads 0: transitions are instant);
 * GBLSTAT.EF_SMRFLEX shows the eFuse SmartReflex class 0 bits given by
 * the "efuse-smrflex" property (0 unless a board sets it), OVRIDE reads
 * 0; MDCFG's fields
 * other than PWRDOM and PDCFG's other than ALWAYSON read 0; FORCE,
 * BLKCHIP1RST, PDMODE, WAKECNT, PWRSW, ISO, EPCGOOD and the interrupt
 * enables are stored only.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitmap.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-psc.h"
#include "hw/core/irq.h"
#include "trace.h"

#define PSC_PID         0x000
#define PSC_GBLCTL      0x010
#define PSC_GBLSTAT     0x014
#define PSC_INTEVAL     0x018
#define PSC_MERRPR      0x040
#define PSC_MERRCR      0x050
#define PSC_PERRPR      0x060
#define PSC_PERRCR      0x068
#define PSC_EPCPR       0x070
#define PSC_EPCCR       0x078
#define PSC_RAILSTAT    0x100
#define PSC_PDCFG       0x400
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PTSTAT      0x128
#define PSC_PTSTAT_H    0x12c
#define PSC_RAILCTL     0x104
#define PSC_RAILSEL     0x108
#define PSC_PDSTAT      0x200
#define PSC_PDCTL       0x300
#define PSC_MDCFG       0x600
#define PSC_MDSTAT      0x800
#define PSC_MDCTL       0xa00

#define PSC_PID_VALUE   0x44820200
#define PDCTL_WMASK     0xb0ff7301
#define MDCTL_WMASK     0x80001f1f
#define PDSTAT_ON       (1u << 9 | 1u << 8)     /* PORDONE, PORZ */
#define PDCFG_ALWAYSON  (1u << 0)
#define GBLSTAT_EF_SMRFLEX_SHIFT 16
#define GBLSTAT_EF_SMRFLEX_MASK  0xfff    /* 27:16 */
#define INTEVAL_ALLEV   (1u << 0)
#define INTEVAL_ERREV   (1u << 1)
#define INTEVAL_EPCEV   (1u << 2)
#define INTEVAL_ERRSET  (1u << 17)
#define INTEVAL_EPCSET  (1u << 18)
#define INTEVAL_GOSET   (1u << 19)
#define MDCFG_PWRDOM_SHIFT 16
#define MDCFG_PWRDOM_MASK  0x1f                 /* 20:16, the sheet's width */
#define MDCTL_LRSTZ     (1u << 8)
#define MDCTL_RESETISO  (1u << 12)
#define MDSTAT_MCKOUT   (1u << 12)
#define MDSTAT_MRSTDONE (1u << 11)
#define MDSTAT_MRSTZ    (1u << 10)
#define MDSTAT_LRSTDONE (1u << 9)
#define MDSTAT_LRSTZ    (1u << 8)

/*
 * LPSC @m takes MDCTL.NEXT into MDSTAT (a GO of its domain, or the clock
 * stop acknowledge it waited for); @mrst collects the module resets whose
 * level changed, for the caller to drive once every LPSC has moved.
 */
static void ti_k3_psc_lpsc_move(TIK3PscState *s, unsigned m,
                                unsigned long *mrst)
{
    uint32_t next = s->mdctl[m] & 0x1f;
    uint32_t st;
    bool on_edge = false;

    /*
     * Sheet 221 MDCTL.NEXT: a reserved value written there is turned
     * into SwRstDisable by the hardware. The key states (sheets 6/221 MDSTAT.STATE, TI's
     * PSC naming): 0 SwRstDisable (clock off, module reset), 1
     * SyncReset (clock on, module reset), 2 Disable (clock off, out of
     * reset), 3 Enable (clock on, out of reset), 4 AutoSleep, 5
     * AutoWake (out of reset, the clock gated by the module's idle
     * handshake): MCKOUT in 1, 3 and 5, MRSTZ from 2 up.
     */
    /* HW-VERIFY(clk): MDCTL.NEXT 4 (AutoSleep) and 5 (AutoWake) are taken at a GO: MDSTAT.STATE 4/5 with MRSTZ, MRSTDONE, LRSTDONE set and MCKOUT 0 in AutoSleep, 1 in AutoWake (a module that idles with no traffic); NEXT 6-31 gives SwRstDisable; TI: workbook sheets 6/221/222 MDCTL.NEXT and MDSTAT.STATE list 4 AutoSleep and 5 AutoWake as key states, MDCFG.AUTOONLY says an LPSC may support only Enable/AutoSleep/AutoWake; the clock and reset in those states are not described; check: on an unused module (BOLTON_PSC0 LPSC 9, LPSC_gpupbist1, PD 1) write PDCTL_1 0x00420304 = 1, MDCTL_9 0x00420A24 = 4, PTCMD 0x00420120 = 2, read MDSTAT_9 0x00420824 (model 0E04h), then MDCTL_9 = 5 and GO (model 1E05h), then MDCTL_9 = 6 and GO (model 0A00h); restore NEXT 0, PDCTL_1 0, GO */
    if (next > 5) {
        next = 0;
    }
    /* HW-VERIFY(clk): after a GO every LPSC of the domain reads MDSTAT.MRSTDONE (bit 11) and LRSTDONE (bit 9) set, in every state, SwRstDisable included, while an LPSC never part of a GO reads them 0; TI: workbook sheet 221 names the bits and gives reset 0; when hardware sets them is not established in this pass (TI U-Boot does not read them); check: md.l 0x00400800 0x80 (PSC0 MDSTAT_0-127) at the U-Boot prompt and compare bits 11 and 9 of modules that are in Enable, of modules switched off again, and of modules never touched */
    st = next | MDSTAT_MRSTDONE | MDSTAT_LRSTDONE;
    st |= next >= 2 ? MDSTAT_MRSTZ : 0;
    /* HW-VERIFY(clk): MDSTAT.MCKOUT (bit 12) is 1 in SyncReset (STATE 1) and Enable (3), 0 in SwRstDisable (0) and Disable (2); MRSTZ (bit 10) is 1 in Disable and Enable; TI: workbook sheet 221 MDSTAT.STATE names only (state 38 "ClockOn (from SwRstDisable to SyncRst)"): the test-writer's reading of the state names (medium confidence); TI U-Boot uses only Enable and SwRstDisable; check: on a module that is off and unused (e.g. LPSC 11, TIMER8, with TIMER8 not in use) write MDCTL_11 0x00400A2C = 1 (SyncReset), PTCMD 0x00400120 = 1, read MDSTAT_11 0x0040082C: the model gives 1A01h (MCKOUT 1, MRSTDONE, LRSTDONE, MRSTZ 0); then NEXT = 2 (Disable): model 0E02h; restore NEXT = 0 and GO */
    st |= (next & 1) ? MDSTAT_MCKOUT : 0;
    st |= (s->mdctl[m] & MDCTL_LRSTZ) ? MDSTAT_LRSTZ : 0;
    if ((s->mdstat[m] & 0x1f) != next) {
        trace_ti_k3_psc_lpsc(object_get_canonical_path_component(
                                 OBJECT(s)), m, s->mdstat[m] & 0x1f, next);
        if ((next == 3) != ((s->mdstat[m] & 0x1f) == 3)) {
            /* HW-VERIFY(clk): MDCTL/MDSTAT.LRSTZ (bit 8) resets to 0 (local reset asserted) and does not gate a core: A72 core 0 runs once PSC0 LPSC 80 (A72SS0_CORE0) reaches Enable with LRSTZ still 0, as TI's R5 SPL leaves it; TI: workbook sheets 221/222 give MDCTL_j and MDSTAT_j reset 0h, LRSTZ 0h; nothing says who sets LRSTZ for the A72 (TI U-Boot ti-power-domain.c only read-modify-writes the state bits): inferred that it does not gate, or that ROM/TIFS sets it; check: at the U-Boot prompt (A72 running) md.l 0x00400B40 1 (MDCTL_80) and md.l 0x00400940 1 (MDSTAT_80): bit 8 set means something (ROM/TIFS) releases the local reset and the model's 0 is wrong; bit 8 clear with the core running means LRSTZ does not gate it */
            on_edge = true;
        }
        /* SwRstDisable or SyncReset entered: the module reset */
        if (next < 2 && (s->mdstat[m] & MDSTAT_MRSTZ)) {
            qemu_irq_pulse(s->lpsc_rst[m]);
        }
    }
    /* the module reset's edges: MRSTZ low in SwRstDisable, SyncReset */
    if (!!(s->mdstat[m] & MDSTAT_MRSTZ) != (next >= 2)) {
        set_bit(m, mrst);
    }
    s->mdstat[m] = st;
    /*
     * Once this LPSC's MDSTAT has its new state (and the GO's domains
     * theirs), so that a receiver reading MDSTAT sees it (ti-dmsc-proc.c,
     * a MAIN R5F's power); the LPSCs after it in this GO not yet (the
     * R5F cluster's lockstep latch looks at its other core).
     */
    if (on_edge) {
        qemu_set_irq(s->lpsc_on[m], next == 3);
    }
}

/*
 * The clock stop handshake (TRM SPRUJ52E 12.1.5.3.9.2: once MCSPI_FCLK
 * or MCSPI_ICLK may be turned off, the module's LPSC raises a clock stop
 * request; 12.4.4.3.3.8 for the
 * MCAN: the clocks may be switched off once the acknowledge is given;
 * 10.3.1.2.2.2 the same request/acknowledge for the PDMA). An LPSC with
 * modules wired by ti_k3_psc_clkstop_connect() raises their request when
 * a GO takes it from a state with its clock on (MCKOUT: SyncReset,
 * Enable, AutoWake) to one with the clock off (SwRstDisable, Disable,
 * AutoSleep) and moves only once every module acknowledges; until then
 * MDSTAT keeps the old state and PTSTAT shows the domain busy. The
 * request stays up while the clock is off and drops at the GO that turns
 * the clock on again (the module's acknowledge follows it down).
 *
 * HW-VERIFY(clk): an LPSC whose module does not acknowledge the clock stop request (McSPI SIDLEMODE 1, no-idle; an MCAN with a transfer pending) keeps its MDSTAT.STATE and PTSTAT.GOSTAT of its domain reads 1 until the acknowledge comes, and a new GO that turns the clock back on withdraws the request; TI: 12.1.5.3.9.2 says the LPSC asserts the request and the module acknowledges it ("no-idle ... never acknowledges ... ensures that the clocks remain active"), workbook sheet 221 PTSTAT GOSTAT "modules on this domain are transitioning"; what the PSC shows while it waits and whether a GO can withdraw it are not described; check: MCSPI0 with SYSCONFIG 0x02100110 = 0xD (SIDLEMODE 1, no-idle) and LPSC 41 in Enable, write MDCTL_41 0x00400AA4 = 2 (Disable) and PTCMD 0x00400120 = 2 (PD 1), read PTSTAT 0x00400128 (model: 2) and MDSTAT_41 0x004008A4 (model: 3, Enable); then SYSCONFIG = 0x5 (SIDLEMODE 0, force-idle): MDSTAT_41 reads 2 and PTSTAT 0 in the model
 */
static bool ti_k3_psc_cs_acked(TIK3PscState *s, unsigned m)
{
    uint8_t all = (1u << s->cs_nmod[m]) - 1;

    return (s->cs_ack[m] & all) == all;
}

static void ti_k3_psc_cs_request(TIK3PscState *s, unsigned m, bool up)
{
    if (s->cs_req_up[m] == up) {
        return;
    }
    s->cs_req_up[m] = up;
    for (unsigned i = 0; i < s->cs_nmod[m]; i++) {
        qemu_set_irq(s->cs_req[m][i], up);
    }
}

/*
 * Before LPSC @m moves at a GO: true if it must wait for the clock stop
 * acknowledge (the request is then up), false to move now.
 */
static bool ti_k3_psc_cs_hold(TIK3PscState *s, unsigned m)
{
    uint32_t next = s->mdctl[m] & 0x1f;
    bool clk_next = next <= 5 && (next & 1);

    if (!s->cs_nmod[m]) {
        return false;
    }
    if (clk_next) {
        s->cs_wait[m] = 0;
        ti_k3_psc_cs_request(s, m, false);
        return false;
    }
    if (!(s->mdstat[m] & MDSTAT_MCKOUT)) {
        return false;       /* the clock is off already */
    }
    ti_k3_psc_cs_request(s, m, true);
    s->cs_wait[m] = !ti_k3_psc_cs_acked(s, m);
    return s->cs_wait[m];
}

/* The acknowledge of module (n % 8) of LPSC (n / 8), a level */
static void ti_k3_psc_cs_ack_in(void *opaque, int n, int level)
{
    TIK3PscState *s = opaque;
    unsigned m = n / TI_K3_PSC_CLKSTOP_MODS;
    uint8_t bit = 1u << (n % TI_K3_PSC_CLKSTOP_MODS);
    DECLARE_BITMAP(mrst, TI_K3_PSC_MAX_LPSC) = { 0 };

    s->cs_ack[m] = level ? s->cs_ack[m] | bit : s->cs_ack[m] & ~bit;
    if (!s->cs_wait[m] || !ti_k3_psc_cs_acked(s, m)) {
        return;
    }
    s->cs_wait[m] = 0;
    ti_k3_psc_lpsc_move(s, m, mrst);
    if (test_bit(m, mrst)) {
        qemu_set_irq(s->lpsc_mrst[m], !(s->mdstat[m] & MDSTAT_MRSTZ));
    }
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

qemu_irq ti_k3_psc_clkstop_connect(TIK3PscState *s, unsigned lpsc,
                                   qemu_irq req)
{
    unsigned i;

    assert(lpsc < TI_K3_PSC_MAX_LPSC &&
           s->cs_nmod[lpsc] < TI_K3_PSC_CLKSTOP_MODS);
    i = s->cs_nmod[lpsc]++;
    s->cs_req[lpsc][i] = req;
    return qemu_allocate_irq(ti_k3_psc_cs_ack_in, s,
                             lpsc * TI_K3_PSC_CLKSTOP_MODS + i);
}

/* PTSTAT word @w: the domains with an LPSC waiting for its acknowledge */
static uint32_t ti_k3_psc_ptstat(TIK3PscState *s, unsigned w)
{
    uint32_t v = 0;

    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (s->cs_wait[m] && s->lpsc_pd[m] / 32 == w) {
            v |= 1u << (s->lpsc_pd[m] % 32);
        }
    }
    return v;
}

static void ti_k3_psc_go(TIK3PscState *s, unsigned first, uint32_t bits)
{
    uint64_t go = 0;
    DECLARE_BITMAP(mrst, TI_K3_PSC_MAX_LPSC) = { 0 };

    for (unsigned i = 0; i < 32; i++) {
        unsigned pd = first + i;

        if ((bits & (1u << i)) && pd < s->num_pd) {
            uint32_t next = s->pdctl[pd] & 1;

            /*
             * "aon-pds": an always-on domain stays on whatever NEXT says
             * (TRM SPRUJ52E 5.2.2 Table 5-12 "PD can be disabled: No";
             * PDCTL.NEXT is still stored as written).
             */
            /* HW-VERIFY(power): a GO of an always-on domain (BOLTON_PSC0 PD 0 GP_Core_CTL and PD 3 PD_DDR3) with PDCTL.NEXT 0 leaves PDSTAT on (301h) and PDCTL.NEXT reads back the 0 written; TI: TRM SPRUJ52E 5.2.2 Table 5-12 "PD can be disabled: No" (modelled as always on), workbook sheet 6 PDCTL NEXT R/W and PDSTAT reset 0 with no word on a refused transition; check: at the U-Boot prompt with DDR3 not in use (or on an unused spare, PD 0): mw.l 0x00420300 0 (PDCTL_0), mw.l 0x00420120 1 (PTCMD), md.l 0x00420200 1 (PDSTAT_0): 301h means the model is right */
            if (pd < 64 && (s->aon_pds & (1ull << pd))) {
                next = 1;
            }
            s->pdstat[pd] = next | (next ? PDSTAT_ON : 0);
            go |= 1ull << pd;
        }
    }
    /* Only the LPSCs of the domains in this GO move (TRM Table 5-11-13) */
    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (!(go & (1ull << s->lpsc_pd[m])) || ti_k3_psc_cs_hold(s, m)) {
            continue;
        }
        ti_k3_psc_lpsc_move(s, m, mrst);
    }
    /* after every LPSC of the GO has its new state */
    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (test_bit(m, mrst)) {
            qemu_set_irq(s->lpsc_mrst[m], !(s->mdstat[m] & MDSTAT_MRSTZ));
        }
    }
    if (go && s->notify) {
        s->notify(s->notify_opaque);
    }
}

/* Any pending bit of the error (MERRPR, PERRPR) or EPC (EPCPR) registers */
static bool ti_k3_psc_err_pending(TIK3PscState *s)
{
    for (unsigned j = 0; j < ARRAY_SIZE(s->merrpr); j++) {
        if (s->merrpr[j]) {
            return true;
        }
    }
    for (unsigned j = 0; j < ARRAY_SIZE(s->perrpr); j++) {
        if (s->perrpr[j]) {
            return true;
        }
    }
    return false;
}

static bool ti_k3_psc_epc_pending(TIK3PscState *s)
{
    for (unsigned j = 0; j < ARRAY_SIZE(s->epcpr); j++) {
        if (s->epcpr[j]) {
            return true;
        }
    }
    return false;
}

/*
 * INTEVAL (no storage): the *SET bits force the combined PSC interrupt,
 * the *EV bits re-evaluate it (SPRUEN8A 2.6.2: "If any events are still
 * active ... the PSCINT is re-asserted").
 */
/* HW-VERIFY(psc): the combined PSC interrupt is an event (pulse): INTEVAL.GOSET, EPCSET or ERRSET written 1 pulses it once; ALLEV pulses it when any MERRPR/PERRPR/EPCPR bit is pending, ERREV when a MERRPR/PERRPR bit is, EPCEV when an EPCPR bit is, else no pulse; TI: workbook sheets 6/221/222 INTEVAL name the bits only ("GOSTAT Interrupt Set", "Combined Interrupt Set", "Re_evaluate combined PSC interrupt"), SPRUEN8A 2.6.2 (C642x PSC) says ALLEV re-asserts PSCINT if any event is active; no J784S4 interrupt map lists a PSC interrupt; check: TI's PSC integration spec or a design contact; on silicon, only if a PSC interrupt reaches an interrupt router (none found) */
static void ti_k3_psc_inteval(TIK3PscState *s, uint32_t val)
{
    bool fire = val & (INTEVAL_GOSET | INTEVAL_EPCSET | INTEVAL_ERRSET);
    bool err = ti_k3_psc_err_pending(s);
    bool epc = ti_k3_psc_epc_pending(s);

    fire |= (val & INTEVAL_ALLEV) && (err || epc);
    fire |= (val & INTEVAL_ERREV) && err;
    fire |= (val & INTEVAL_EPCEV) && epc;
    if (fire) {
        qemu_irq_pulse(s->psc_int);
    }
}

static void ti_k3_psc_go_pd(TIK3PscState *s, unsigned pd)
{
    ti_k3_psc_go(s, pd & ~31u, 1u << (pd & 31));
}

/*
 * The DMSC's firmware path (TISCI SET_DEVICE, SET_DEVICE_RESETS), as TI's
 * firmware drives a PSC: the domain's PDCTL.NEXT on if the module is to
 * leave SwRstDisable, MDCTL.NEXT with LRSTZ and RESETISO, then a GO of the
 * domain (the same writes as TI U-Boot's ti-power-domain.c).
 */
void ti_k3_psc_set_module(TIK3PscState *s, unsigned lpsc, unsigned next,
                          bool lrstz, bool reset_iso)
{
    unsigned pd;

    if (lpsc >= s->num_lpsc) {
        return;
    }
    pd = s->lpsc_pd[lpsc];
    s->mdctl[lpsc] = (s->mdctl[lpsc] &
                      ~(0x1fu | MDCTL_LRSTZ | MDCTL_RESETISO)) |
                     (next & 0x1f) | (lrstz ? MDCTL_LRSTZ : 0) |
                     (reset_iso ? MDCTL_RESETISO : 0);
    if (next) {
        s->pdctl[pd] |= 1;
    }
    ti_k3_psc_go_pd(s, pd);
}

void ti_k3_psc_set_domain(TIK3PscState *s, unsigned pd, bool on)
{
    if (pd >= s->num_pd) {
        return;
    }
    s->pdctl[pd] = (s->pdctl[pd] & ~1u) | on;
    ti_k3_psc_go_pd(s, pd);
}

unsigned ti_k3_psc_module_state(const TIK3PscState *s, unsigned lpsc)
{
    return lpsc < s->num_lpsc ? s->mdstat[lpsc] & 0x3f : 0;
}

bool ti_k3_psc_domain_on(const TIK3PscState *s, unsigned pd)
{
    return pd < s->num_pd && (s->pdstat[pd] & 1);
}

unsigned ti_k3_psc_lpsc_domain(const TIK3PscState *s, unsigned lpsc)
{
    return lpsc < s->num_lpsc ? s->lpsc_pd[lpsc] : 0;
}

uint32_t ti_k3_psc_num_lpsc(const TIK3PscState *s)
{
    return s->num_lpsc;
}

void ti_k3_psc_set_notify(TIK3PscState *s, void (*fn)(void *opaque),
                          void *opaque)
{
    s->notify = fn;
    s->notify_opaque = opaque;
}

bool ti_k3_psc_module_lrstz(const TIK3PscState *s, unsigned lpsc)
{
    return lpsc < s->num_lpsc && (s->mdctl[lpsc] & MDCTL_LRSTZ);
}

bool ti_k3_psc_module_reset_iso(const TIK3PscState *s, unsigned lpsc)
{
    return lpsc < s->num_lpsc && (s->mdctl[lpsc] & MDCTL_RESETISO);
}

void ti_k3_psc_next_reset_warm(TIK3PscState *s)
{
    s->warm_next = true;
}

void ti_k3_psc_set_refresh(TIK3PscState *s, void (*fn)(void *opaque),
                           void *opaque)
{
    s->refresh = fn;
    s->refresh_opaque = opaque;
}

void ti_k3_psc_refresh(TIK3PscState *s)
{
    if (s->refresh) {
        s->refresh(s->refresh_opaque);
    }
}

static bool ti_k3_psc_idx(hwaddr off, hwaddr base, unsigned n, unsigned *i)
{
    if (off < base || off >= base + n * 4) {
        return false;
    }
    *i = (off - base) / 4;
    return true;
}

static uint64_t ti_k3_psc_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3PscState *s = opaque;
    unsigned i;

    ti_k3_psc_refresh(s);
    if (off == PSC_PID) {
        return PSC_PID_VALUE;
    }
    /* HW-VERIFY(clk): a PSC transition (PTCMD GO) completes at once: PTSTAT (128h, 12Ch) always reads 0, MDSTAT.STATE and PDSTAT.STATE take NEXT with no transitional state (21h-2Bh) ever visible; TI: workbook sheets 221/222 list PTSTAT GOSTAT and the transitional STATE values; the time a transition takes is not documented; TI U-Boot ti-power-domain.c polls PTSTAT and MDSTAT bits 5:4 clear; check: from JTAG on the R5F (or a tight U-Boot loop), for a module that is off (e.g. LPSC 11, TIMER8: MDCTL 0x00400A2C, MDSTAT 0x0040082C, PD 0) write MDCTL = 3, PTCMD 0x00400120 = 1, then read PTSTAT 0x00400128 and MDSTAT at once: the model is right about the end state (PTSTAT 0, MDSTAT low 6 bits 3); non-zero first reads are the transition the model skips */
    if (off == PSC_PTSTAT || off == PSC_PTSTAT_H) {
        /* busy only while an LPSC waits for its clock stop acknowledge */
        return ti_k3_psc_ptstat(s, off == PSC_PTSTAT_H);
    }
    if (off == PSC_PTCMD || off == PSC_PTCMD_H) {
        return 0;
    }
    /*
     * GBLCTL (IO_ANA_CTL R), GBLSTAT (EF_SMRFLEX, OVRIDE R), RAILSTAT
     * (RAILNUM, RAILCNT R): read-only, reset 0; INTEVAL and the clear
     * registers have no storage and read 0 (sheets 6, 222, 223).
     */
    /* HW-VERIFY(psc): GBLCTL.IO_ANA_CTL (15:8) is read-only and reads 0, GBLSTAT reads 0 with no eFuse value given (EF_SMRFLEX 27:16, OVRIDE 0) and RAILSTAT reads 0 once a transition is done; TI: workbook sheets 6/221/222 give IO_ANA_CTL access R (it "directly drives io_ana_pdctl_po[7:0]"), EF_SMRFLEX "Smart reflex class0 bits" R reset 0, what silicon's eFuse puts there is not given; check: md.l 0x00420010 3 (BOLTON_PSC0 GBLCTL, GBLSTAT, INTEVAL) and md.l 0x00400010 3 (PSC0) at the U-Boot prompt, then mw.l 0x00420010 0xff00 and read again: the model gives 0 for all */
    if (off == PSC_GBLCTL || off == PSC_INTEVAL || off == PSC_RAILSTAT) {
        return 0;
    }
    if (off == PSC_GBLSTAT) {
        /*
         * EF_SMRFLEX (27:16, R): "Smart reflex class0 bits", from the
         * eFuse ("efuse-smrflex", latched by chip_1_rst as every eFuse
         * value; a property, so constant here); OVRIDE (0, R) 0.
         */
        /* HW-VERIFY(psc): GBLSTAT.OVRIDE (bit 0, "PSC Override Status") reads 0 on a part in functional mode, and EF_SMRFLEX 27:16 carries the 12 SmartReflex class 0 eFuse bits unchanged (same value in PSC0, WKUP_PSC0 and BOLTON_PSC0); TI: workbook sheets 6/221/222 give the field names, access R and reset 0 only (reset source chip_rst.chip_1_rst_n), which eFuse word feeds EF_SMRFLEX is not given; check: md.l 0x00400014 1, md.l 0x42000014 1 and md.l 0x00420014 1 at the U-Boot prompt: bit 0 clear in all, bits 27:16 equal in all three (non-zero on an AVS-trimmed part) */
        return (s->efuse_smrflex & GBLSTAT_EF_SMRFLEX_MASK) <<
               GBLSTAT_EF_SMRFLEX_SHIFT;
    }
    if (ti_k3_psc_idx(off, PSC_MERRPR, DIV_ROUND_UP(s->num_lpsc, 32), &i)) {
        return s->merrpr[i];
    }
    if (ti_k3_psc_idx(off, PSC_PERRPR, DIV_ROUND_UP(s->num_pd, 32), &i)) {
        return s->perrpr[i];
    }
    if (ti_k3_psc_idx(off, PSC_EPCPR, DIV_ROUND_UP(s->num_pd, 32), &i)) {
        return s->epcpr[i];
    }
    if (ti_k3_psc_idx(off, PSC_MERRCR, DIV_ROUND_UP(s->num_lpsc, 32), &i) ||
        ti_k3_psc_idx(off, PSC_PERRCR, DIV_ROUND_UP(s->num_pd, 32), &i) ||
        ti_k3_psc_idx(off, PSC_EPCCR, DIV_ROUND_UP(s->num_pd, 32), &i)) {
        return 0;
    }
    if (ti_k3_psc_idx(off, PSC_PDCFG, s->num_pd, &i)) {
        /* HW-VERIFY(psc): PDCFG_0.ALWAYSON (bit 0) is 1 in PSC0 and WKUP_PSC0 (domain 0, GP_Core_CTL / PD_WKUP, "PD can be disabled: No") and 0 elsewhere, BOLTON_PSC0 included; ICEPICK (3) and MEMSLPKWK (1) read 0 everywhere; TI: workbook sheets 6/221/222 give PDCFG reset 0 (generic) and name the fields; TRM SPRUJ52E 5.2.2 Tables 5-11..5-13 give "PD can be disabled" only; which domains silicon marks AlwaysON or IcePick is not given; check: md.l 0x00400400 43, md.l 0x42000400 2 and md.l 0x00420400 8 at the U-Boot prompt: bit 3 set on the domains of cores (A72, C7x, R5F) would show ICEPICK the model lacks */
        /* HW-VERIFY(power): BOLTON_PSC0 PDCFG_0 and PDCFG_3 read ALWAYSON 0 although PD 0 and PD 3 are always on ("aon-pds": on from reset, a GO to off leaves them on); TI: workbook sheet 6 PDCFG_j reset 0h (ALWAYSON 0) for every j against TRM SPRUJ52E 5.2.2 Table 5-12 "PD can be disabled: No" for PD 0 (GP_Core_CTL) and PD 3 (PD_DDR3); the model keeps the workbook's register value and the table's behaviour; check: md.l 0x00420400 8 at the U-Boot prompt: bit 0 set in words 0 and 3 means silicon reports them AlwaysON and the register should follow the table */
        return (s->alwayson && i == 0) ? PDCFG_ALWAYSON : 0;
    }
    if (off == PSC_RAILCTL) {
        return s->railctl;
    }
    if (off == PSC_RAILSEL) {
        return s->railsel;
    }
    if (ti_k3_psc_idx(off, PSC_PDSTAT, s->num_pd, &i)) {
        return s->pdstat[i];
    }
    if (ti_k3_psc_idx(off, PSC_PDCTL, s->num_pd, &i)) {
        return s->pdctl[i];
    }
    if (ti_k3_psc_idx(off, PSC_MDCFG, s->num_lpsc, &i)) {
        /* PWRDOM only; the other fields' RTL constants are not given */
        /* HW-VERIFY(clk): PSC0 MDCFG_j.PWRDOM (bits 20:16) of an LPSC on power domain 32-42 reads the domain number's low 5 bits (LPSC 110 on PD 32 reads 0, LPSC 127 on PD 42 reads 10); TI: silent: workbook sheet 221 gives PWRDOM 5 bits wide (31:21 reserved) while TRM SPRUJ52E Table 5-11 puts LPSCs 110-127 on domains 32-42; check: md.l 0x004007B8 1 (MDCFG_110 = 0x00400600 + 4*110) and md.l 0x004007FC 1 (MDCFG_127) at the U-Boot prompt or devmem2 from Linux: bits 20:16 = 0 and 10 with bit 21 clear means the model is right; a set bit 21 or another value shows silicon's encoding */
        return (s->lpsc_pd[i] & MDCFG_PWRDOM_MASK) << MDCFG_PWRDOM_SHIFT;
    }
    if (ti_k3_psc_idx(off, PSC_MDSTAT, s->num_lpsc, &i)) {
        return s->mdstat[i];
    }
    if (ti_k3_psc_idx(off, PSC_MDCTL, s->num_lpsc, &i)) {
        return s->mdctl[i];
    }
    qemu_log_mask(LOG_UNIMP, "%s: read of offset 0x%" HWADDR_PRIx "\n",
                  TYPE_TI_K3_PSC, off);
    return 0;
}

static void ti_k3_psc_write(void *opaque, hwaddr off, uint64_t val,
                            unsigned size)
{
    TIK3PscState *s = opaque;
    unsigned i;

    if (off == PSC_PTCMD || off == PSC_PTCMD_H) {
        ti_k3_psc_go(s, off == PSC_PTCMD ? 0 : 32, val);
    } else if (off == PSC_RAILCTL) {
        /*
         * RAILCTL 15:0 and RAILSEL 31:0 R/W, reset 0 (sheets 222 l.45,
         * 223 l.45, 6 l.45; RAILSEL l.49): stored, no rail is modelled.
         */
        s->railctl = val & 0xffff;
    } else if (off == PSC_RAILSEL) {
        s->railsel = val;
    } else if (off == PSC_INTEVAL) {
        ti_k3_psc_inteval(s, val);
    } else if (ti_k3_psc_idx(off, PSC_MERRCR, DIV_ROUND_UP(s->num_lpsc, 32),
                             &i)) {
        s->merrpr[i] &= ~(uint32_t)val;     /* W1TC */
    } else if (ti_k3_psc_idx(off, PSC_PERRCR, DIV_ROUND_UP(s->num_pd, 32),
                             &i)) {
        s->perrpr[i] &= ~(uint32_t)val;
    } else if (ti_k3_psc_idx(off, PSC_EPCCR, DIV_ROUND_UP(s->num_pd, 32),
                             &i)) {
        s->epcpr[i] &= ~(uint32_t)val;
    } else if (off == PSC_PID || off == PSC_GBLCTL || off == PSC_GBLSTAT ||
               off == PSC_RAILSTAT || off == PSC_PTSTAT ||
               off == PSC_PTSTAT_H ||
               ti_k3_psc_idx(off, PSC_MERRPR, DIV_ROUND_UP(s->num_lpsc, 32),
                             &i) ||
               ti_k3_psc_idx(off, PSC_PERRPR, DIV_ROUND_UP(s->num_pd, 32),
                             &i) ||
               ti_k3_psc_idx(off, PSC_EPCPR, DIV_ROUND_UP(s->num_pd, 32),
                             &i) ||
               ti_k3_psc_idx(off, PSC_PDSTAT, s->num_pd, &i) ||
               ti_k3_psc_idx(off, PSC_PDCFG, s->num_pd, &i) ||
               ti_k3_psc_idx(off, PSC_MDCFG, s->num_lpsc, &i) ||
               ti_k3_psc_idx(off, PSC_MDSTAT, s->num_lpsc, &i)) {
        /* read-only (sheets 6, 222, 223): the write has no effect */
    } else if (ti_k3_psc_idx(off, PSC_PDCTL, s->num_pd, &i)) {
        s->pdctl[i] = val & PDCTL_WMASK;
    } else if (ti_k3_psc_idx(off, PSC_MDCTL, s->num_lpsc, &i)) {
        s->mdctl[i] = val & MDCTL_WMASK;
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: write 0x%" PRIx64 " to offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_PSC, val, off);
    }
}

static const MemoryRegionOps ti_k3_psc_ops = {
    .read = ti_k3_psc_read,
    .write = ti_k3_psc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/*
 * Reset: every LPSC back to SwRstDisable (MDSTAT 0), so every "lpsc-on"
 * output goes low, in the hold phase as QEMU's reset rules want (no
 * outputs in enter). A receiver runs while the rest of the machine is in
 * reset too, in an order QEMU doesn't fix: it must not act on a device or
 * CPU being reset (the J784S4 SoC ignores the edge for A72 core 0 while
 * the DMSC is in reset, see ti-j784s4.c).
 */
static void ti_k3_psc_reset_on(TIK3PscState *s, unsigned m);

/*
 * A warm reset with reset isolation (ti_k3_psc_next_reset_warm(), TRM
 * SPRUJ52E 5.3.7.5 step 3 and its Note): "Power domains are not reset by
 * RESET_REQz if-and-only-if a LPSC in the power domain is configured to be
 * reset isolated"; the isolated LPSCs' "resets and clocks are not
 * affected", while the other LPSCs of that domain are reset (the Note's
 * LPSC 95 next to isolated 93 and 94). So an LPSC with MDCTL.RESETISO
 * keeps MDCTL, MDSTAT and its clock stop handshake, its domain keeps
 * PDCTL and PDSTAT, and its "lpsc-on" does not move (hold phase); every
 * other LPSC and domain takes the reset as before.
 */
/* HW-VERIFY(clk): a MAIN warm reset (RESET_REQz, SW_MAIN_WARMRST) leaves a PSC0 LPSC whose MDCTL.RESETISO (bit 12) is set exactly as it was (MDCTL including NEXT and RESETISO, MDSTAT state) and its power domain on, in any module state (Enable as well as Disable), while another LPSC of the same domain goes back to SwRstDisable; a MAIN power-on reset (PORz, SW_MAIN_POR) resets them all; TI: TRM SPRUJ52E 5.3.7.5 step 3 and its Note (PD_R5FSS_0, LPSCs 93-95) for RESET_REQz; the Note's "Power Domain 24 cannot be reset when the LPSCs are active" leaves open whether an isolated LPSC in Disable or SwRstDisable also keeps its domain, and the "PSC0 LPSC Features" table it cites (which LPSCs can isolate) is not in SPRUJ52E, so the model honours RESETISO on every LPSC; check: on the EVM from the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a), MAIN R5FSS0 idle: PSC0 PDCTL_24 0x00400360 = 1, MDCTL_93 0x00400B74 = 0x1003, MDCTL_95 0x00400B7C = 3, PTCMD 0x00400120 = 0x01000000; then 0x43018174 = 0x00060000 (SW_MAIN_WARMRST), wait for 0x43018178 bit 0; read 0x00400B74 (model 0x1003), 0x00400974 (MDSTAT_93, model state 3), 0x0040097C (MDSTAT_95, model state 0), 0x00400260 (PDSTAT_24, model state 1) */
static void ti_k3_psc_reset_enter(Object *obj, ResetType type)
{
    TIK3PscState *s = TI_K3_PSC(obj);
    uint32_t pdctl[TI_K3_PSC_MAX_PD], pdstat[TI_K3_PSC_MAX_PD];
    uint32_t mdctl[TI_K3_PSC_MAX_LPSC], mdstat[TI_K3_PSC_MAX_LPSC];
    uint8_t cs_wait[TI_K3_PSC_MAX_LPSC], cs_req_up[TI_K3_PSC_MAX_LPSC];
    bool warm = s->warm_next;

    s->warm_next = false;
    memset(s->iso_kept, 0, sizeof(s->iso_kept));
    for (unsigned m = 0; warm && m < s->num_lpsc; m++) {
        s->iso_kept[m] = !!(s->mdctl[m] & MDCTL_RESETISO);
    }
    memcpy(pdctl, s->pdctl, sizeof(pdctl));
    memcpy(pdstat, s->pdstat, sizeof(pdstat));
    memcpy(mdctl, s->mdctl, sizeof(mdctl));
    memcpy(mdstat, s->mdstat, sizeof(mdstat));
    memcpy(cs_wait, s->cs_wait, sizeof(cs_wait));
    memcpy(cs_req_up, s->cs_req_up, sizeof(cs_req_up));

    memset(s->pdctl, 0, sizeof(s->pdctl));
    memset(s->pdstat, 0, sizeof(s->pdstat));
    memset(s->mdctl, 0, sizeof(s->mdctl));
    memset(s->mdstat, 0, sizeof(s->mdstat));
    s->railctl = 0;
    s->railsel = 0;
    memset(s->merrpr, 0, sizeof(s->merrpr));
    memset(s->perrpr, 0, sizeof(s->perrpr));
    memset(s->epcpr, 0, sizeof(s->epcpr));
    /* no GO waits; the request lines drop in the hold phase */
    memset(s->cs_wait, 0, sizeof(s->cs_wait));
    /*
     * "alwayson" (MAIN PSC0 and WKUP_PSC0): domain 0, "PD can be disabled:
     * No" (TRM SPRUJ52E 5.2.2 Tables 5-11, 5-13, GP_Core_CTL and
     * PD_WKUP), and LPSC 0, LPSC_main_alwayson / LPSC_wkup_alwayson with
     * the modules the running cores need, are on: PDSTAT on, MDCTL and
     * MDSTAT Enable (LRSTZ 0, the model's reset, see the header). The
     * register workbook gives 0 for every PDSTAT/MDSTAT; that is before
     * the ROM runs (reading: the state software finds is on).
     */
    /* HW-VERIFY(clk): in PSC0 and WKUP_PSC0 power domain 0 and LPSC 0 are on before any software runs: PDSTAT_0 = 301h (STATE 1, PORZ, PORDONE), MDCTL_0 = 3, MDSTAT_0 = 1E03h (Enable, MCKOUT, MRSTZ, MRSTDONE, LRSTDONE; LRSTZ 0); TI: workbook sheets 221/222 give reset 0 for every PDSTAT and MDSTAT; TRM SPRUJ52E Tables 5-11 and 5-13 say PD 0 "PD can be disabled: No" and name LPSC 0 LPSC_main_alwayson / LPSC_wkup_alwayson; the reading (the test-writer's B49 and the model's) is that the sheet's 0 is not what software finds; check: with JTAG on the MCU R5F halted at the first instruction of tiboot3 read 0x00400200 (PSC0 PDSTAT_0), 0x00400800 (MDSTAT_0), 0x00400A00 (MDCTL_0) and 0x42000200, 0x42000800, 0x42000A00 (WKUP_PSC0); at the U-Boot prompt md.l of the same also tells whether bit 8 (LRSTZ) is set, which the model leaves 0 */
    if (s->alwayson) {
        s->pdctl[0] = 1;
        s->pdstat[0] = 1 | PDSTAT_ON;
        s->mdctl[0] = 3;
        s->mdstat[0] = 3 | MDSTAT_MCKOUT | MDSTAT_MRSTDONE | MDSTAT_MRSTZ |
                       MDSTAT_LRSTDONE;
    }
    /*
     * "boot-lpsc": the LPSC of the core TI's ROM runs on (WKUP_PSC0 LPSC
     * 19, LPSC_mcu_r5_0 in PD 1 PD_MCU_Pulsar, TRM SPRUJ52E Table 5-13),
     * set by the SoC when that core is a CPU: a core that runs is powered
     * and out of module reset, so PD and LPSC read on as for LPSC 0.
     */
    /* HW-VERIFY(clk): WKUP_PSC0 power domain 1 and LPSC 19 (MCU_R5FSS0 core 0, the boot core) are on when software first reads them: PDSTAT_1 = 301h, MDCTL_19 = 3, MDSTAT_19 = 1E03h, so TISCI GET_DEVICE 346 reads current state ON while that core runs; TI: TRM SPRUJ52E Table 5-13 names LPSC_mcu_r5_0 19 in PD_MCU_Pulsar 1 ("PD can be disabled: Yes"), workbook sheet 223 gives reset 0, the ROM boot chapter says the ROM runs on MCU R5F core 0; the state left by ROM/TIFS is not stated; check: at the R5 SPL's first instruction (JTAG on MCU R5F core 0) read 0x42000204 (PDSTAT_1), 0x4200084C (MDSTAT_19), 0x42000A4C (MDCTL_19); and from the U-Boot prompt md.l the same addresses */
    /*
     * "rom-lpscs": the LPSCs TI's boot ROM turns on for the boot it does
     * and leaves on when it starts the R5 SPL (set by the SoC on the ROM
     * route), in Enable as the boot core's LPSC above.
     */
    for (unsigned m = 0; m < s->num_lpsc; m++) {
        bool rom = m < 32 && (s->rom_lpscs & BIT(m));

        if (m == s->boot_lpsc || rom) {
            unsigned pd = s->lpsc_pd[m];

            s->pdctl[pd] = 1;
            s->pdstat[pd] = 1 | PDSTAT_ON;
            s->mdctl[m] = 3;
            s->mdstat[m] = 3 | MDSTAT_MCKOUT | MDSTAT_MRSTDONE |
                           MDSTAT_MRSTZ | MDSTAT_LRSTDONE;
        }
    }
    /*
     * "pd-on": domains the SoC names on from reset (J784S4 PSC0 PD 1,
     * PD_mcanss, "PD can be disabled: No", see ti-j784s4.c), and the
     * always-on "aon-pds" (BOLTON_PSC0 PD 0 and 3): PDCTL.NEXT
     * and PDSTAT on, PORZ and PORDONE set; their LPSCs stay in
     * SwRstDisable until software enables them.
     */
    for (unsigned pd = 0; pd < s->num_pd && pd < 64; pd++) {
        if ((s->pd_on | s->aon_pds) & (1ull << pd)) {
            s->pdctl[pd] = 1;
            s->pdstat[pd] = 1 | PDSTAT_ON;
        }
    }
    /*
     * "on-lpsc": the LPSCs the boot flow QEMU stands in for leaves in
     * Enable (the J784S4's direct boot, -kernel or tispl=: what TI's R5
     * SPL turns on before it starts the A72, see ti-j784s4.c), with their
     * domains on, as a GO to Enable leaves them (LRSTZ 0, as the model's
     * other GOs from MDCTL 3).
     */
    for (unsigned i = 0; i < s->num_on_lpsc; i++) {
        if (s->on_lpsc[i] < s->num_lpsc) {
            ti_k3_psc_reset_on(s, s->on_lpsc[i]);
        }
    }
    /* the reset-isolated LPSCs and their domains, as they were */
    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (s->iso_kept[m]) {
            unsigned pd = s->lpsc_pd[m];

            s->pdctl[pd] = pdctl[pd];
            s->pdstat[pd] = pdstat[pd];
            s->mdctl[m] = mdctl[m];
            s->mdstat[m] = mdstat[m];
            s->cs_wait[m] = cs_wait[m];
            s->cs_req_up[m] = cs_req_up[m];
        }
    }
}

/* LPSC @m and its power domain on, as a GO to Enable leaves them */
static void ti_k3_psc_reset_on(TIK3PscState *s, unsigned m)
{
    unsigned pd = s->lpsc_pd[m];

    s->pdctl[pd] |= 1;
    s->pdstat[pd] = 1 | PDSTAT_ON;
    s->mdctl[m] = (s->mdctl[m] & ~0x1fu) | 3;
    s->mdstat[m] = 3 | MDSTAT_MCKOUT | MDSTAT_MRSTDONE | MDSTAT_MRSTZ |
                   MDSTAT_LRSTDONE;
}

static void ti_k3_psc_reset_hold(Object *obj, ResetType type)
{
    TIK3PscState *s = TI_K3_PSC(obj);

    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (s->iso_kept[m]) {
            continue;       /* reset-isolated: its outputs do not move */
        }
        qemu_set_irq(s->lpsc_on[m], (s->mdstat[m] & 0x1f) == 3);
        s->cs_req_up[m] = 1;            /* forces the lines low */
        ti_k3_psc_cs_request(s, m, false);
    }
}

static void ti_k3_psc_realize(DeviceState *dev, Error **errp)
{
    TIK3PscState *s = TI_K3_PSC(dev);

    if (!s->num_pd || s->num_pd > TI_K3_PSC_MAX_PD ||
        !s->num_lpsc || s->num_lpsc > TI_K3_PSC_MAX_LPSC) {
        error_setg(errp, "num-pd must be 1-%d and num-lpsc 1-%d",
                   TI_K3_PSC_MAX_PD, TI_K3_PSC_MAX_LPSC);
        return;
    }
    if (s->num_lpsc_pd != s->num_lpsc) {
        error_setg(errp, "lpsc-pd must give the domain of each of the %u "
                   "LPSCs (%u given)", s->num_lpsc, s->num_lpsc_pd);
        return;
    }
    for (unsigned m = 0; m < s->num_lpsc; m++) {
        if (s->lpsc_pd[m] >= s->num_pd) {
            error_setg(errp, "lpsc-pd[%u] = %u, but num-pd is %u", m,
                       s->lpsc_pd[m], s->num_pd);
            return;
        }
    }
    for (unsigned i = 0; i < s->num_on_lpsc; i++) {
        if (s->on_lpsc[i] >= s->num_lpsc) {
            error_setg(errp, "on-lpsc[%u] = %u, but num-lpsc is %u", i,
                       s->on_lpsc[i], s->num_lpsc);
            return;
        }
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_psc_ops, s,
                          TYPE_TI_K3_PSC, TI_K3_PSC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
    qdev_init_gpio_out_named(dev, s->lpsc_on, "lpsc-on", s->num_lpsc);
    qdev_init_gpio_out_named(dev, s->lpsc_rst, "lpsc-rst", s->num_lpsc);
    qdev_init_gpio_out_named(dev, s->lpsc_mrst, "lpsc-mrst", s->num_lpsc);
    qdev_init_gpio_out_named(dev, &s->psc_int, "psc-int", 1);
}

static const VMStateDescription vmstate_ti_k3_psc = {
    .name = TYPE_TI_K3_PSC,
    .version_id = 4,
    /* 2: RAILCTL, RAILSEL; 3: pending bits; 4: clock stop handshake */
    .minimum_version_id = 4,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(pdctl, TIK3PscState, TI_K3_PSC_MAX_PD),
        VMSTATE_UINT32_ARRAY(pdstat, TIK3PscState, TI_K3_PSC_MAX_PD),
        VMSTATE_UINT32_ARRAY(mdctl, TIK3PscState, TI_K3_PSC_MAX_LPSC),
        VMSTATE_UINT32_ARRAY(mdstat, TIK3PscState, TI_K3_PSC_MAX_LPSC),
        VMSTATE_UINT32(railctl, TIK3PscState),
        VMSTATE_UINT32(railsel, TIK3PscState),
        VMSTATE_UINT32_ARRAY(merrpr, TIK3PscState, TI_K3_PSC_MAX_LPSC / 32),
        VMSTATE_UINT32_ARRAY(perrpr, TIK3PscState, TI_K3_PSC_MAX_PD / 32),
        VMSTATE_UINT32_ARRAY(epcpr, TIK3PscState, TI_K3_PSC_MAX_PD / 32),
        VMSTATE_UINT8_ARRAY(cs_ack, TIK3PscState, TI_K3_PSC_MAX_LPSC),
        VMSTATE_UINT8_ARRAY(cs_req_up, TIK3PscState, TI_K3_PSC_MAX_LPSC),
        VMSTATE_UINT8_ARRAY(cs_wait, TIK3PscState, TI_K3_PSC_MAX_LPSC),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_psc_properties[] = {
    DEFINE_PROP_UINT32("num-pd", TIK3PscState, num_pd, TI_K3_PSC_MAX_PD),
    DEFINE_PROP_UINT32("num-lpsc", TIK3PscState, num_lpsc,
                       TI_K3_PSC_MAX_LPSC),
    DEFINE_PROP_ARRAY("lpsc-pd", TIK3PscState, num_lpsc_pd, lpsc_pd,
                      qdev_prop_uint8, uint8_t),
    DEFINE_PROP_BOOL("alwayson", TIK3PscState, alwayson, false),
    DEFINE_PROP_UINT32("boot-lpsc", TIK3PscState, boot_lpsc, UINT32_MAX),
    DEFINE_PROP_UINT32("rom-lpscs", TIK3PscState, rom_lpscs, 0),
    DEFINE_PROP_UINT64("pd-on", TIK3PscState, pd_on, 0),
    DEFINE_PROP_UINT64("aon-pds", TIK3PscState, aon_pds, 0),
    DEFINE_PROP_UINT32("efuse-smrflex", TIK3PscState, efuse_smrflex, 0),
    DEFINE_PROP_ARRAY("on-lpsc", TIK3PscState, num_on_lpsc, on_lpsc,
                      qdev_prop_uint8, uint8_t),
};

static void ti_k3_psc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.enter = ti_k3_psc_reset_enter;
    rc->phases.hold = ti_k3_psc_reset_hold;
    dc->realize = ti_k3_psc_realize;
    dc->vmsd = &vmstate_ti_k3_psc;
    dc->user_creatable = false;
    device_class_set_props(dc, ti_k3_psc_properties);
}

static const TypeInfo ti_k3_psc_types[] = {
    {
        .name = TYPE_TI_K3_PSC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3PscState),
        .class_init = ti_k3_psc_class_init,
    },
};

DEFINE_TYPES(ti_k3_psc_types)
