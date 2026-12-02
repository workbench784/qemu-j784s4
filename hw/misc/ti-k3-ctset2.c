/*
 * TI K3 CTSET2: counter/timer set for hardware event trace and profiling
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 85_DMPAC0_CTSET_0 (region CTSET2_WRAP_CFG_CTSET2_CFG, 190 registers,
 * 8 KB); TRM SPRUJ52E 6.8 (DMPAC) and 13.3.6 (CTSET hardware event trace
 * and profiling). Only facts are taken: offsets, resets, field bit ranges
 * and access. The same CTSET2 block sits in VPAC0/1 and DEBUGSS0; the SoC
 * maps one instance, DMPAC0_CTSET_0 at 0x0F420000.
 *
 * Modelled (each register at its offset, TI's reset, TI's R/W bits; the
 * table hw/misc/ti-k3-ctset2-regs.c.inc is generated from the sheet by
 * scripts/ti-k3-ctset2.py):
 * - CTSETID, SETSTR (RESETDONE, HWFIFOEMPTY), STPFEAT1, CTCNTL, CTNUMDBG
 *   read TI's reset; writes are ignored.
 *   HW-VERIFY(dmpac): CTCNTL reads 0 (TI's reset: NUMCNTR, NUMTIMR, NUMINPT, NUMSTM, REVID and NUMCOREMD all 0) although the block has 32 counters (CTCR0-31, CTCNTR0-31) and 16 interval registers (CTINTVLR0-15); TI: sheet 85 CTCNTL gives every field R with reset 0h and names them "Number of counters in the module", "Number of timers in the module", silent on why they read 0; check: on a board with DMPAC0 powered read 0x0F420800: 0 means the model is right, else NUMCNTR (bits 12:7) and NUMTIMR (17:13) give the counts the model should read.
 * - CTSETSYSCFG: IDLEMODE stored; SOFTRESET reads 0 (TI: reset of the
 *   CTSET's logic, not its registers; done at once, nothing else to reset).
 * - CTOWNn (0-31): OWNERSHIP takes the write commands release (0), claim
 *   (1), enable (2), nop (3) and reads Available (0), Claimed (1) or
 *   Enabled (2); DBG_OVERIDE always reads 1; CURRENT_OWNER reads 1 for an
 *   application owner, 0 for a debugger owner (MemTxAttrs.debug of the
 *   claiming write), 0 while Available.
 *   HW-VERIFY(dmpac): claim only from Available, enable only from Claimed, release from any state, other commands leave the state; TI: sheet 85 CTOWNn gives the read and write encodings, not the transitions; check: on a board write 0x40000000 then 0x80000000 to 0x0F420A80, read 0xA0000000 | owner bit; write 0x80000000 to 0x0F420A84 from Available and read 0x20000000.
 *   HW-VERIFY(dmpac): a claim makes CURRENT_OWNER 0 (debugger owned) when the claiming write is a debug access (MemTxAttrs.debug: gdbstub) and 1 (application owned) otherwise, whatever the write's DBG_OVERIDE bit (29) holds; TI: sheet 85 CTOWNn DBG_OVERIDE "indicates the debugger is Claiming the resource, always reads back as 1", CURRENT_OWNER "1=Ap owned, 0=Dbg owned", silent on what marks a claim as the debugger's; check: on a board from the A72 write 0x40000000 to 0x0F420A80 and read it (0x70000000 means the model is right), release (write 0), then write 0x60000000 and read it: 0x60000000 would mean the written DBG_OVERIDE bit makes the claim a debugger's.
 * - CTCRn (0-31): every R/W field stored except DBG_TRIG_STAT (bit 12,
 *   set by an interval match with DBG, write 1 clears it) and MODESEL
 *   (15:14), stored only from a debug access (TI: writable only by debug
 *   accesses; MemTxAttrs.debug, the gdbstub's).
 *   HW-VERIFY(dmpac): an application write to CTCRn MODESEL is dropped, the rest of the word is written; TI: sheet 85 CTCRn says MODESEL is only writable by debug accesses; check: on a board write 0xC001 to 0x0F420A00 from the A72, read back 0x1.
 * - Counters (CTCNTRn, read only; TI: incremented when the events
 *   configured in CTCRn are asserted, the high counter of a chain on the
 *   low one's roll-over). The event inputs are the GPIO inputs "event"
 *   0-255 (CTCRn INPSEL and WDRESET are 8 bits). Counter n runs while
 *   CTCRn ENBL or its CTGNBL0 bit (counters 0-7) is set, CTCRn RESET is
 *   clear and no interval match stopped it:
 *   occurrence mode (DURMODE 0) counts each rising edge of input INPSEL;
 *   duration mode (DURMODE 1) counts the cycles of the clock "clk-hz"
 *   (720 MHz, the DMPAC clock) while input INPSEL is high; watchdog mode
 *   (WDMODE, timers only) counts cycles from a rising edge of input INPSEL
 *   (the start event, from 0) and goes back to 0 on a rising edge of input
 *   WDRESET. A 32-bit count wraps to 0. CTCRn RESET holds the count at 0;
 *   a 1 written to a CTGRST0 bit (counters 0-7) clears that count (the bit
 *   reads 0: TI's self-clearing).
 *   Chain: an odd counter with CTCRn CHAIN counts the roll-overs of the even
 *   counter below it, not its input; with CTCR2k CHNSDW a read of CTCNTR2k
 *   latches CTCNTR2k+1, which a read of CTCNTR2k+1 then returns.
 *   Timers (counters 0-15, which have CTINTVLR0-15): a count reaching
 *   CTINTVLRn is an interval match: CTCRn INT sets CTIRQSTAT_RAW bit n, DBG
 *   sets DBG_TRIG_STAT; with RESTART the count starts again from 0, without
 *   it the counter stops at the interval until it is reset, disabled or
 *   RESET.
 *   HW-VERIFY(dmpac): the event input map of DMPAC0's CTSET is unknown, so on the SoC no "event" input is connected and every counter reads 0 unless a qtest drives an input; TI: TRM 13.3.6 says the CTSET counts hardware events qualified by an event ID and 13.3.6.3 maps only SOC_DEBUGCELL's inputs (MCAN), sheet 85 gives INPSEL "Counter Timer input selection", no DMPAC list; check: TI's VHWA/SDL code or a CCS DMPAC profiling setup naming INPSEL values, or on a board enable CTCR0 with INPSEL 0..255 in turn during a vhwa_sde_test frame and read 0x0F420B80.
 *   HW-VERIFY(dmpac): a counter runs when CTCRn ENBL or its CTGNBL bit is set (either enables it), CTGNBL0/CTGRST0 bits 0-7 are counters 0-7 and CTGNBL1/CTGRST1 (counters 32-63, none here) act on nothing; TI: sheet 85 CTGNBL0 "enables Counter 0 to 31" with an 8-bit field, CTGRST likewise, CTCRn ENBL "Counter enable control", silent on how the two combine; check: on a board with an input known to toggle, count with CTCR0 ENBL 0 and CTGNBL0 1, then ENBL 1 and CTGNBL0 0.
 *   HW-VERIFY(dmpac): occurrence mode counts rising edges, duration mode counts clock cycles while the input is high, CTSETCFG EVENTLEVEL does not change either; TI: CTCRn DURMODE "duration or occurrence mode", the clock and the edge are silent; check: as above, with a level of known length.
 *   HW-VERIFY(dmpac): CTCRn RESET holds the count at 0 while set; TI: "Counter reset control"; check: write CTCR0 = 3 during counting and read CTCNTR0.
 *   HW-VERIFY(dmpac): the interval match is the count becoming equal to CTINTVLRn, an interval of 0 never matches (the reset value: a plain counter), only counters 0-15 have it, it sets CTIRQSTAT_RAW bit n; without RESTART the counter stops there until reset (RESET, CTGRST) or disabled; TI: CTCRn INT "generate interrupt on interval match", RESTART "restart the timer after an interval match", CTIRQSTAT_RAW "interrupts generated for each timer", CTINTVLRn "interval match value", silent on the comparison and on the stop; check: duration mode on a known input with CTINTVLR0 = 1000, INT, read 0x0F420C04 and 0x0F420B80.
 *   HW-VERIFY(dmpac): the watchdog mode starts from 0 on the start event and a WDRESET event sets the count to 0 and keeps it running; TI: CTCRn WDRESET "WD reset event input selector", INPSEL "for WD mode it is the start event selector", the counting is silent; check: as above with WDMODE.
 *   HW-VERIFY(dmpac): CTCRn CHAIN on the odd counter makes it the high half of the even one (it counts the roll-overs), CHNSDW on the even counter makes its read latch the odd one for the next read; TI: CHAIN links the counter to its neighbour, CHNSDW gives a shadow for chained reads and applies to even-numbered counters only, CTCNTRn with CHNSHD set counts each roll-over of the low counter; check: chain counters 0/1 in duration mode for 6 s at 720 MHz and read 0x0F420B80 then 0x0F420B84.
 *   HW-VERIFY(dmpac): OVRFLW is stored and does nothing (no overflow flag or interrupt), FILTER and CTFILTn are stored and do not gate counting (DMPAC has no CPU mode bus); TI: OVRFLW's text repeats DURMODE's ("duration or occurrence mode"), FILTER uses CTMODEFILTERn modes of a CPU; check: TI's CTSET documentation.
 * - CTGRST0/1 (self-clearing, read 0) and STPFFCR FORCEFLUSH (bit 5,
 *   self-clearing): done at once, read 0.
 * - Interrupt: CTIRQSTAT_RAW (an interval match with INT sets bit n; write
 *   1 sets a bit, for software tests), CTIRQSTAT (reads RAW & enable,
 *   write 1 clears the RAW bit), CTIRQENABLE_SET / _CLR (one enable state:
 *   write 1 sets / clears, both read it), CT_EOI (EOI bit stored). The
 *   output line ("irq", sysbus IRQ 0) is high while CTIRQSTAT is non-zero;
 *   on the SoC the DMPAC set's goes to DMPAC0_INTD_0 input 193 (CTSET_PULSE).
 *   HW-VERIFY(dmpac): CTIRQSTAT_RAW / CTIRQSTAT / CTIRQENABLE_SET / _CLR follow TI's usual IRQSTATUS_RAW (W1S), IRQSTATUS (W1C), IRQENABLE_SET / _CLR convention (one enable state); TI: sheet 85 gives all four as plain R/W; check: on a board write 1 to 0x0F420C04, read 0x0F420C08 = 0; write 1 to 0x0F420C0C, read 0x0F420C10 = 1 and 0x0F420C08 = 1; write 1 to 0x0F420C08, read 0x0F420C04 = 0.
 * - Every other register (SETEVTENBLn, CTSETCFG, SETSPLREG, SETMSTID,
 *   CTUSERACCCTL, CTSTM*, CTDBGSGLn, CTFILTn, STPTCR, STPTID, STPASYNC,
 *   STPFFCR AUTOFLUSH/ASYNCPE) keeps its R/W bits.
 * Not modelled: system event detection and capture (SETEVTENBLn,
 * CTSETCFG), the debug time input (DBGTIMELOW/HI read 0), the debug
 * signal selection (CTDBGSGLn), the STM/STP trace export (CCM/CSM
 * messages), the CTSETCFG CLAIM protocol (stored as R/W bits) and the
 * CTUSERACCCTL access checks.
 *   HW-VERIFY(dmpac): CTSETCFG bits other than CLAIM (31:28) are written whatever CLAIM holds; TI: sheet 85 says ownership must be claimed through CLAIM to program them, without the CLAIM encodings; check: on a board after reset write 0x20000090 to 0x0F420024 and read it back.
 * - Property "num-timers" (16 or 0): 0 for the sets without interval
 *   timers, the C71x core debug sets (workbook sheet 061, region
 *   ..._DBG_CPAC0_DBG_CPAC0 from +0x8000: the same 190 registers less
 *   CTINTVLR0-15, 174); there 0x840-0x87C read 0 and take no write and no
 *   counter has an interval match. The other sheet 061 sets (cluster and
 *   C71x CTSET) have all 190.
 * - Properties "num-counters" (default 32) and "num-match-timers" (default
 *   16): the counters the set has and how many of them (the first) are
 *   timers with an interval match. The VPAC sets (TRM 6.7.2.10: 8
 *   counters, 4 of them timers) take 8 / 4: counters 8-31 there never
 *   count (CTCNTRn reads 0) and counters 4-7 never match; their registers
 *   keep TI's R/W bits (sheet 248 lists all 32 and CTINTVLR0-15). The
 *   VPAC feeds its events (TRM Table 6-129) as one pulse each on the
 *   "event" input of index + 1 (ti-j784s4-vpac-top.c.inc).
 *   HW-VERIFY(vpac): INPSEL k selects TI's Event(k) of Table 6-129 (1-based, INPSEL 0 selects none) and a counter enabled by CTCRn ENBL or CTGNBL0 alone counts (as DMPAC's above); TI: sheet 248 INPSEL "input selection", CTGNBL0 "enables the corresponding counter", the numbering and how ENBL and CTGNBL0 combine are silent; check: on an EVM with VPAC0 on write CTCR0 (0x03802A00) = 0x00390001 (INPSEL 0x39: Table 6-129 index 56, NF frame done, if 1-based) with CTGNBL0 (0x038029F0) = 0, run one PDK vhwa_nf_test frame and read CTCNTR0 (0x03802B80): 1 means the model is right; 0 with INPSEL 0x38 counting 1 means INPSEL is the 0-based index; 0 for both means CTGNBL0 must be set as well
 * A system reset brings TI's reset values back (legacy reset) and clears
 * the counts; the inputs keep their levels (their sources' state).
 * Sub-word accesses read and write the bytes of their word; 64-bit ones
 * are two 32-bit ones.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "hw/misc/ti-k3-ctset2.h"
#include "migration/vmstate.h"
#include "trace.h"

enum {
    R_CTSETSYSCFG   = 0x010 / 4,
    R_CTINTVLR0     = 0x840 / 4,
    R_CTGNBL0       = 0x9f0 / 4,
    R_CTGRST0       = 0x9f8 / 4,
    R_CTGRST1       = 0x9fc / 4,
    R_CTCR0         = 0xa00 / 4,
    R_CTOWN0        = 0xa80 / 4,
    R_CTCNTR0       = 0xb80 / 4,
    R_CT_EOI        = 0xc00 / 4,
    R_CTIRQSTAT_RAW = 0xc04 / 4,
    R_CTIRQSTAT     = 0xc08 / 4,
    R_CTIRQEN_SET   = 0xc0c / 4,
    R_CTIRQEN_CLR   = 0xc10 / 4,
    R_STPFFCR       = 0x1814 / 4,
};

#define NCNT                TI_K3_CTSET2_NCNT
#define CTCR_ENBL           (1u << 0)
#define CTCR_RESET          (1u << 1)
#define CTCR_CHAIN          (1u << 2)
#define CTCR_DURMODE        (1u << 3)
#define CTCR_CHNSDW         (1u << 7)
#define CTCR_INT            (1u << 8)
#define CTCR_DBG            (1u << 9)
#define CTCR_RESTART        (1u << 10)
#define CTCR_WDMODE         (1u << 11)
#define CTCR_DBG_TRIG_STAT  (1u << 12)
#define CTCR_MODESEL        (3u << 14)
#define CTCR_INPSEL(v)      extract32(v, 16, 8)
#define CTCR_WDRESET(v)     extract32(v, 24, 8)
#define CTSETSYSCFG_SOFTRESET (1u << 0)
#define CTOWN_OWNERSHIP_SH  30
#define CTOWN_DBG_OVERIDE   (1u << 29)
#define CTOWN_CURRENT_OWNER (1u << 28)
#define STPFFCR_FORCEFLUSH  (1u << 5)
#define CNT_RANGE           (1ull << 32)

enum { OWN_AVAILABLE, OWN_CLAIMED, OWN_ENABLED };

typedef struct Ctset2Reg {
    uint16_t off;
    uint32_t reset;
    uint32_t rw;        /* TI's R/W bits */
    const char *name;
} Ctset2Reg;

#include "ti-k3-ctset2-regs.c.inc"

/* word index -> 1 + row of ctset2_regs, 0 for a word the sheet leaves out */
static uint8_t ctset2_row[TI_K3_CTSET2_NREGS];

static bool ctset2_is_intvlr(unsigned idx)
{
    return idx >= R_CTINTVLR0 && idx < R_CTINTVLR0 + 16;
}

static const Ctset2Reg *ctset2_find(TIK3Ctset2State *s, unsigned idx)
{
    if (idx >= TI_K3_CTSET2_NREGS || !ctset2_row[idx] ||
        (ctset2_is_intvlr(idx) && s->num_timers == 0)) {
        return NULL;
    }
    return &ctset2_regs[ctset2_row[idx] - 1];
}

/* The bits a write keeps: TI's R/W bits less the model's own handling. */
static uint32_t ctset2_wmask(const Ctset2Reg *r, unsigned idx, bool debug)
{
    switch (idx) {
    case R_CTSETSYSCFG:
        return r->rw & ~CTSETSYSCFG_SOFTRESET;
    case R_CTGRST0:
    case R_CTGRST1:
        return 0;
    case R_STPFFCR:
        return r->rw & ~STPFFCR_FORCEFLUSH;
    default:
        if (idx >= R_CTCR0 && idx < R_CTCR0 + NCNT) {
            return r->rw & ~CTCR_DBG_TRIG_STAT & (debug ? ~0u : ~CTCR_MODESEL);
        }
        return r->rw;
    }
}

/* ---- counters ---- */

static uint32_t ctcr(TIK3Ctset2State *s, unsigned n)
{
    return s->regs[R_CTCR0 + n];
}

/* a timer: CTINTVLRn present and n below num-match-timers */
static bool ctset2_is_timer(TIK3Ctset2State *s, unsigned n)
{
    return n < s->num_timers && n < s->num_match_timers;
}

static bool ctset2_evt(TIK3Ctset2State *s, unsigned e)
{
    return extract32(s->evt[e / 32], e % 32, 1);
}

/* ENBL or the global enable (CTGNBL0 bits 0-7), RESET clear */
static bool ctset2_enabled(TIK3Ctset2State *s, unsigned n)
{
    bool global = n < 8 && extract32(s->regs[R_CTGNBL0], n, 1);

    if (n >= s->num_counters) {
        return false;   /* no such counter in this set: reads 0 */
    }
    return ((ctcr(s, n) & CTCR_ENBL) || global) &&
           !(ctcr(s, n) & CTCR_RESET);
}

static bool ctset2_running(TIK3Ctset2State *s, unsigned n)
{
    return ctset2_enabled(s, n) && !extract32(s->stopped, n, 1);
}

/* the high (odd) counter of a chain: counts the low one's roll-overs */
static bool ctset2_chained_high(TIK3Ctset2State *s, unsigned n)
{
    return (n & 1) && (ctcr(s, n) & CTCR_CHAIN);
}

static bool ctset2_wdmode(TIK3Ctset2State *s, unsigned n)
{
    return ctset2_is_timer(s, n) && (ctcr(s, n) & CTCR_WDMODE);
}

/* counting clock cycles now */
static bool ctset2_clocked(TIK3Ctset2State *s, unsigned n)
{
    if (!ctset2_running(s, n) || ctset2_chained_high(s, n)) {
        return false;
    }
    if (ctset2_wdmode(s, n)) {
        return extract32(s->wd_run, n, 1);
    }
    return (ctcr(s, n) & CTCR_DURMODE) && ctset2_evt(s, CTCR_INPSEL(ctcr(s, n)));
}

static uint64_t ctset2_cycles(TIK3Ctset2State *s)
{
    return muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), s->clk_hz,
                    NANOSECONDS_PER_SECOND);
}

static void ctset2_match(TIK3Ctset2State *s, unsigned n)
{
    if (ctcr(s, n) & CTCR_INT) {
        s->regs[R_CTIRQSTAT_RAW] |= 1u << n;
    }
    if (ctcr(s, n) & CTCR_DBG) {
        s->regs[R_CTCR0 + n] |= CTCR_DBG_TRIG_STAT;
    }
}

static void ctset2_advance(TIK3Ctset2State *s, unsigned n, uint64_t k);

/* @k roll-overs of counter @n: to the high counter of its chain */
static void ctset2_carry(TIK3Ctset2State *s, unsigned n, uint64_t k)
{
    if (!(n & 1) && ctset2_chained_high(s, n + 1) &&
        ctset2_running(s, n + 1)) {
        ctset2_advance(s, n + 1, k);
    }
}

/* Count @k events or cycles on counter @n (running). */
static void ctset2_advance(TIK3Ctset2State *s, unsigned n, uint64_t k)
{
    uint64_t ivl = ctset2_is_timer(s, n) ? s->regs[R_CTINTVLR0 + n] : 0;
    bool timer = ivl != 0;      /* an interval of 0 never matches */
    uint64_t cur = s->regs[R_CTCNTR0 + n];

    while (k) {
        uint64_t to_wrap = CNT_RANGE - cur;
        uint64_t to_match = UINT64_MAX;
        uint64_t step;

        if (timer) {
            to_match = (ivl - cur) & (CNT_RANGE - 1);
            if (!to_match) {
                to_match = CNT_RANGE;
            }
        }
        /* ivl != 0: a match and a roll-over never fall on the same count */
        step = MIN(k, MIN(to_wrap, to_match));
        k -= step;
        cur += step;
        if (step == to_wrap) {
            cur = 0;
            ctset2_carry(s, n, 1);
        }
        if (step != to_match) {
            continue;
        }
        ctset2_match(s, n);
        if (!(ctcr(s, n) & CTCR_RESTART)) {
            s->stopped |= 1u << n;
            break;
        }
        cur = 0;
        /* whole periods left: match again (the status is sticky) */
        k %= ivl;
    }
    s->regs[R_CTCNTR0 + n] = cur;
}

/* Bring the clocked counters up to now (before any change of state). */
static void ctset2_sync(TIK3Ctset2State *s)
{
    uint64_t now = ctset2_cycles(s);

    for (unsigned n = 0; n < NCNT; n++) {
        if (ctset2_clocked(s, n) && now > s->last_cyc[n]) {
            ctset2_advance(s, n, now - s->last_cyc[n]);
        }
        s->last_cyc[n] = now;
    }
}

/* After a change of state: what it stops, then the next timer. */
static void ctset2_settle(TIK3Ctset2State *s)
{
    uint64_t next = UINT64_MAX;

    for (unsigned n = 0; n < NCNT; n++) {
        bool on = (ctcr(s, n) & CTCR_ENBL) ||
                  (n < 8 && extract32(s->regs[R_CTGNBL0], n, 1));

        if (ctcr(s, n) & CTCR_RESET) {
            s->regs[R_CTCNTR0 + n] = 0;
            on = false;
        }
        if (!on) {
            s->stopped &= ~(1u << n);
        }
        if (!on || !ctset2_wdmode(s, n)) {
            s->wd_run &= ~(1u << n);
        }
    }
    /*
     * Counts are brought up to date lazily (on a read, a write, an input);
     * the timer is needed only for what shows at once: a match setting a
     * status bit not yet set, and a roll-over into a chain's high counter
     * (which may match in turn).
     */
    for (unsigned n = 0; n < NCNT; n++) {
        uint64_t cur = s->regs[R_CTCNTR0 + n];
        uint64_t delta = UINT64_MAX;
        uint32_t c = ctcr(s, n);

        if (!ctset2_clocked(s, n)) {
            continue;
        }
        if (!(n & 1) && ctset2_chained_high(s, n + 1)) {
            delta = CNT_RANGE - cur;
        }
        if (ctset2_is_timer(s, n) && s->regs[R_CTINTVLR0 + n] &&
            (((c & CTCR_INT) &&
              !extract32(s->regs[R_CTIRQSTAT_RAW], n, 1)) ||
             ((c & CTCR_DBG) && !(c & CTCR_DBG_TRIG_STAT)))) {
            uint64_t m = (s->regs[R_CTINTVLR0 + n] - cur) & (CNT_RANGE - 1);

            delta = MIN(delta, m ? m : CNT_RANGE);
        }
        if (delta != UINT64_MAX) {
            next = MIN(next, s->last_cyc[n] + delta);
        }
    }
    if (next == UINT64_MAX) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, muldiv64_round_up(next, NANOSECONDS_PER_SECOND,
                                              s->clk_hz));
    }
}

static uint32_t ctset2_irqstat(TIK3Ctset2State *s)
{
    return s->regs[R_CTIRQSTAT_RAW] & s->irq_enable;
}

static void ctset2_update_irq(TIK3Ctset2State *s)
{
    qemu_set_irq(s->irq, ctset2_irqstat(s) != 0);
}

static void ctset2_timer(void *opaque)
{
    TIK3Ctset2State *s = opaque;

    ctset2_sync(s);
    ctset2_settle(s);
    ctset2_update_irq(s);
}

static void ctset2_event_in(void *opaque, int e, int level)
{
    TIK3Ctset2State *s = opaque;

    if (ctset2_evt(s, e) == !!level) {
        return;
    }
    ctset2_sync(s);
    s->evt[e / 32] = deposit32(s->evt[e / 32], e % 32, 1, !!level);
    for (unsigned n = 0; level && n < NCNT; n++) {
        uint32_t c = ctcr(s, n);

        if (!ctset2_running(s, n) || ctset2_chained_high(s, n)) {
            continue;
        }
        if (ctset2_wdmode(s, n)) {
            if (CTCR_WDRESET(c) == e) {
                s->regs[R_CTCNTR0 + n] = 0;
            }
            if (CTCR_INPSEL(c) == e && !extract32(s->wd_run, n, 1)) {
                s->regs[R_CTCNTR0 + n] = 0;
                s->wd_run |= 1u << n;
            }
        } else if (!(c & CTCR_DURMODE) && CTCR_INPSEL(c) == e) {
            ctset2_advance(s, n, 1);
        }
    }
    ctset2_settle(s);
    ctset2_update_irq(s);
}

static uint32_t ctset2_read_word(TIK3Ctset2State *s, unsigned idx)
{
    switch (idx) {
    case R_CTIRQSTAT:
        return ctset2_irqstat(s);
    case R_CTIRQEN_SET:
    case R_CTIRQEN_CLR:
        return s->irq_enable;
    default:
        if (idx >= R_CTCNTR0 && idx < R_CTCNTR0 + NCNT) {
            unsigned n = idx - R_CTCNTR0;
            bool sdw = ctcr(s, n & ~1u) & CTCR_CHNSDW;

            if (sdw && (n & 1)) {
                return s->shadow[n / 2];
            }
            if (sdw) {
                s->shadow[n / 2] = s->regs[idx + 1];
            }
        }
        return s->regs[idx];
    }
}

static void ctset2_own_write(TIK3Ctset2State *s, unsigned idx, uint32_t val,
                             uint32_t bytes, bool debug)
{
    uint32_t cur = s->regs[idx] >> CTOWN_OWNERSHIP_SH;
    uint32_t next = cur;
    uint32_t owner = s->regs[idx] & CTOWN_CURRENT_OWNER;

    if (!(bytes & 0xff000000u)) {
        return;     /* the command byte was not written */
    }
    switch (val >> CTOWN_OWNERSHIP_SH) {
    case 0:         /* release */
        next = OWN_AVAILABLE;
        owner = 0;
        break;
    case 1:         /* claim */
        if (cur == OWN_AVAILABLE) {
            next = OWN_CLAIMED;
            owner = debug ? 0 : CTOWN_CURRENT_OWNER;
        }
        break;
    case 2:         /* enable */
        if (cur == OWN_CLAIMED) {
            next = OWN_ENABLED;
        }
        break;
    default:        /* nop */
        break;
    }
    s->regs[idx] = (next << CTOWN_OWNERSHIP_SH) | CTOWN_DBG_OVERIDE | owner;
}

/* @val: the written bytes in their lanes; @bytes: the lanes written. */
static void ctset2_write_word(TIK3Ctset2State *s, unsigned idx, uint32_t val,
                              uint32_t bytes, bool debug)
{
    const Ctset2Reg *r = ctset2_find(s, idx);
    uint32_t ones = val & bytes;
    uint32_t mask;

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to reserved offset 0x%x\n",
                      TYPE_TI_K3_CTSET2, idx * 4);
        return;
    }
    ctset2_sync(s);
    switch (idx) {
    case R_CTIRQSTAT_RAW:
        s->regs[idx] |= ones;
        break;
    case R_CTIRQSTAT:
        s->regs[R_CTIRQSTAT_RAW] &= ~ones;
        break;
    case R_CTIRQEN_SET:
        s->irq_enable |= ones;
        break;
    case R_CTIRQEN_CLR:
        s->irq_enable &= ~ones;
        break;
    case R_CTGRST0:
        /* self-clearing: the counts of counters 0-7 are cleared at once */
        for (unsigned n = 0; n < 8; n++) {
            if (extract32(ones, n, 1)) {
                s->regs[R_CTCNTR0 + n] = 0;
                s->stopped &= ~(1u << n);
            }
        }
        break;
    default:
        if (idx >= R_CTOWN0 && idx < R_CTOWN0 + NCNT) {
            ctset2_own_write(s, idx, val, bytes, debug);
            break;
        }
        /*
         * SOFTRESET, CTGRST1 RESET (counters 32-63: none) and FORCEFLUSH
         * are self-clearing: done at once (nothing behind them is
         * modelled), they read 0. CT_EOI's output is a level: no re-arm.
         */
        mask = ctset2_wmask(r, idx, debug) & bytes;
        if (idx >= R_CTCR0 && idx < R_CTCR0 + NCNT) {
            s->regs[idx] &= ~(ones & CTCR_DBG_TRIG_STAT);
        }
        s->regs[idx] = (s->regs[idx] & ~mask) | (val & mask);
        break;
    }
    ctset2_settle(s);
    ctset2_update_irq(s);
}

static uint64_t ctset2_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3Ctset2State *s = TI_K3_CTSET2(opaque);
    unsigned idx = addr / 4, sh = (addr & 3) * 8;
    uint64_t v;

    if (!ctset2_find(s, idx)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_CTSET2, addr);
        return 0;
    }
    if (idx >= R_CTCNTR0 && idx < R_CTCNTR0 + NCNT) {
        ctset2_sync(s);
        ctset2_settle(s);
        ctset2_update_irq(s);
    }
    v = extract64(ctset2_read_word(s, idx), sh, size * 8);
    trace_ti_k3_ctset2_read(addr, size, v);
    return v;
}

static MemTxResult ctset2_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size, MemTxAttrs attrs)
{
    TIK3Ctset2State *s = TI_K3_CTSET2(opaque);
    unsigned sh = (addr & 3) * 8;
    uint32_t bytes = (uint32_t)MAKE_64BIT_MASK(sh, size * 8);

    trace_ti_k3_ctset2_write(addr, size, val, attrs.debug);
    ctset2_write_word(s, addr / 4, (uint32_t)(val << sh), bytes, attrs.debug);
    return MEMTX_OK;
}

static MemTxResult ctset2_read_attrs(void *opaque, hwaddr addr, uint64_t *val,
                                     unsigned size, MemTxAttrs attrs)
{
    *val = ctset2_read(opaque, addr, size);
    return MEMTX_OK;
}

static const MemoryRegionOps ctset2_ops = {
    .read_with_attrs = ctset2_read_attrs,
    .write_with_attrs = ctset2_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ti_k3_ctset2_reset(DeviceState *dev)
{
    TIK3Ctset2State *s = TI_K3_CTSET2(dev);
    uint64_t now = ctset2_cycles(s);

    memset(s->regs, 0, sizeof(s->regs));
    for (int i = 0; i < ARRAY_SIZE(ctset2_regs); i++) {
        const Ctset2Reg *r = &ctset2_regs[i];

        if (!ctset2_is_intvlr(r->off / 4) || s->num_timers) {
            s->regs[r->off / 4] = r->reset;
        }
    }
    s->irq_enable = 0;
    /* the inputs' levels are their sources' state: kept */
    for (unsigned n = 0; n < NCNT; n++) {
        s->last_cyc[n] = now;
    }
    s->stopped = 0;
    s->wd_run = 0;
    memset(s->shadow, 0, sizeof(s->shadow));
    timer_del(s->timer);
    ctset2_update_irq(s);
}

static void ti_k3_ctset2_init(Object *obj)
{
    TIK3Ctset2State *s = TI_K3_CTSET2(obj);

    memory_region_init_io(&s->iomem, obj, &ctset2_ops, s, TYPE_TI_K3_CTSET2,
                          TI_K3_CTSET2_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_in_named(DEVICE(obj), ctset2_event_in, "event",
                            TI_K3_CTSET2_NEVT);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ctset2_timer, s);
}

static int ti_k3_ctset2_post_load(void *opaque, int version_id)
{
    TIK3Ctset2State *s = opaque;

    ctset2_settle(s);
    return 0;
}

static const VMStateDescription vmstate_ti_k3_ctset2 = {
    .name = TYPE_TI_K3_CTSET2,
    .version_id = 2,
    .minimum_version_id = 2,
    .post_load = ti_k3_ctset2_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3Ctset2State, TI_K3_CTSET2_NREGS),
        VMSTATE_UINT32(irq_enable, TIK3Ctset2State),
        VMSTATE_UINT32_ARRAY(evt, TIK3Ctset2State, TI_K3_CTSET2_NEVT / 32),
        VMSTATE_UINT64_ARRAY(last_cyc, TIK3Ctset2State, TI_K3_CTSET2_NCNT),
        VMSTATE_UINT32(stopped, TIK3Ctset2State),
        VMSTATE_UINT32(wd_run, TIK3Ctset2State),
        VMSTATE_UINT32_ARRAY(shadow, TIK3Ctset2State, TI_K3_CTSET2_NCNT / 2),
        VMSTATE_TIMER_PTR(timer, TIK3Ctset2State),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_ctset2_realize(DeviceState *dev, Error **errp)
{
    TIK3Ctset2State *s = TI_K3_CTSET2(dev);

    if (s->num_timers != 0 && s->num_timers != 16) {
        error_setg(errp, "%s: num-timers must be 0 or 16", TYPE_TI_K3_CTSET2);
        return;
    }
    if (!s->clk_hz) {
        error_setg(errp, "%s: clk-hz must not be 0", TYPE_TI_K3_CTSET2);
        return;
    }
    if (s->num_counters > TI_K3_CTSET2_NCNT ||
        s->num_match_timers > s->num_counters) {
        error_setg(errp, "%s: num-counters must be at most %d and "
                   "num-match-timers at most num-counters",
                   TYPE_TI_K3_CTSET2, TI_K3_CTSET2_NCNT);
    }
}

static const Property ti_k3_ctset2_properties[] = {
    DEFINE_PROP_UINT32("num-timers", TIK3Ctset2State, num_timers, 16),
    DEFINE_PROP_UINT32("clk-hz", TIK3Ctset2State, clk_hz, 720000000),
    DEFINE_PROP_UINT32("num-counters", TIK3Ctset2State, num_counters,
                       TI_K3_CTSET2_NCNT),
    DEFINE_PROP_UINT32("num-match-timers", TIK3Ctset2State, num_match_timers,
                       16),
};

static void ti_k3_ctset2_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    for (int i = 0; i < ARRAY_SIZE(ctset2_regs); i++) {
        ctset2_row[ctset2_regs[i].off / 4] = i + 1;
    }
    dc->realize = ti_k3_ctset2_realize;
    device_class_set_props(dc, ti_k3_ctset2_properties);

    device_class_set_legacy_reset(dc, ti_k3_ctset2_reset);
    dc->vmsd = &vmstate_ti_k3_ctset2;
    dc->desc = "TI K3 CTSET2 counter/timer set";
}

static const TypeInfo ti_k3_ctset2_types[] = {
    {
        .name = TYPE_TI_K3_CTSET2,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3Ctset2State),
        .instance_init = ti_k3_ctset2_init,
        .class_init = ti_k3_ctset2_class_init,
    },
};

DEFINE_TYPES(ti_k3_ctset2_types)
