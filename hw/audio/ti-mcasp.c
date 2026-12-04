/*
 * TI McASP (Multichannel Audio Serial Port): CFG port, DATA port, AFIFO
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The CFG port (MCASPn_CFG, 8 KiB, sysbus mmio 0) and the DATA port
 * (MCASPn_DMA, 4 KiB at CFG + 0x8000, mmio 1) of one McASP of TI's J784S4 (TRM
 * SPRUJ52E 12.5.2; registers and resets from TI's register workbook
 * J784S4_Registers_Public_20250808, sheet 156_MCASP0, the same for
 * MCASP0-4). Built to TI's documents; TI's Linux 11.02.18 davinci-mcasp
 * is the driver it was checked against.
 *
 * Modelled:
 * - every register of the sheet at its offset with TI's reset and its
 *   R/W fields as the sheet's Access column types them (read-only bits
 *   read their fixed value, the W one-shot CLKxADJ/HCLKxADJ read 0);
 *   PID reads 44307B02h; all 111 checked by qtest /j784s4-mcasp/regs
 *   against a table generated from the sheet;
 * - GBLCTL and its aliases (sheet GBLCTL, RGBLCTL, XGBLCTL; 12.5.2.3.8):
 *   RGBLCTL writes only bits 4:0 of GBLCTL, XGBLCTL only bits 12:8, both
 *   read GBLCTL; a written bit reads back at once (latched);
 * - transmit data ready (12.5.2.3.11.1.1; sheets GBLCTL XSRCLR, XSTAT
 *   XDATA, SRCTLn XRDY): XSRCLR 0 to 1 sets XRDY of every serializer in
 *   transmit mode (SRMOD 1) and XDATA; XSRCLR 1 to 0 clears the XRDY
 *   flags; a write of XBUFn clears that serializer's XRDY, and XDATA falls
 *   once no transmit serializer has XRDY left; SRMOD set to receive or
 *   inactive clears that serializer's XRDY (a return to transmit does not
 *   bring it back: XSRCLR 0 to 1 or a slot that moves its buffer does);
 *   XRDY reads 0 for a serializer that is not a transmitter, RRDY for one
 *   not a receiver;
 * - the time base (mcasp_slot_ns()): AUXCLK ("auxclk-hz") through the
 *   HCLK and CLK dividers gives ACLK, a time slot lasts XSSZ/RSSZ ACLK
 *   cycles, a frame XMOD/RMOD slots (burst: one; 2-32 TDM); one tick of
 *   a virtual-clock timer per slot while the frame sync generator and a
 *   state machine are out of reset (GBLCTL XFRST and XSMRST; RFRST and
 *   RSMRST, or the transmitter's clock and frame sync when ACLKXCTL ASYNC
 *   is 0); XSLOT/RSLOT count the slots; XSTAFRM/RSTAFRM at slot 0;
 * - the serializers (12.5.2.3.11.1): in an active slot (XTDM/RTDM bit, or
 *   every slot in burst mode) each transmitter moves XRBUFn through the
 *   transmit format unit (XMASK and XPAD/XPBIT, XROT, XRVRS) to its shift
 *   register and sets XRDY, an unwritten buffer underruns (XUNDRN, zeros
 *   go out); each receiver takes its slot through the receive format unit
 *   (RRVRS, RROT, RMASK and RPAD/RPBIT) into XRBUFn and sets RRDY, an
 *   unread buffer overruns (ROVRN); XDATA/RDATA, XLAST/RLAST on a TDM
 *   frame's last slot; what a receiver shifts in: its loopback partner's
 *   slot (DLBCTL DLBEN, ORD, 12.5.2.3.15) or its AXR pin's level;
 * - the DMA requests (12.5.2.3.14; qdev outputs "dma-tx" AXEVT, "dma-rx"
 *   AREVT, one pulse per request, XEVTCTL XDATDMA / PIDTCTL RDATDMA 0):
 *   one per slot that moved data, or through the AFIFO;
 * - the DATA port (12.5.2.3.11.1.3): a write goes to the lowest
 *   transmitter with XRDY set (none: XDMAERR), a read takes the lowest
 *   receiver with RRDY set (none: RDMAERR); XBUSEL/RBUSEL choose the
 *   port that serves XRBUFn (the other's accesses ignored);
 * - the AFIFO (12.5.2.3.12): Write and Read FIFOs of 64 words
 *   (WFIFOCTL/RFIFOCTL WENA/RENA, WNUMDMA/RNUMDMA words per McASP request,
 *   WNUMEVT/RNUMEVT words per host request; WFIFOSTS/RFIFOSTS levels;
 *   disabling flushes; enabling the Write FIFO asks the host at once);
 * - XBUFn and RBUFn are the CFG port views of one buffer XRBUFn per
 *   serializer (12.5.2.3.11.1.4);
 * - clock failure detection (12.5.2.3.16.6): while the high-frequency
 *   divider runs (XHCLKRST/RHCLKRST), a measurement 32 AHCLKX/AHCLKR
 *   periods after each change counts interface clocks ("sysclk-hz",
 *   prescaled by XPS/RPS) into XCNT/RCNT and sets XCKFAIL/RCKFAIL outside
 *   XMIN..XMAX; a W1C of the flag starts the next measurement;
 * - XSTAT/RSTAT (12.5.2.3.13, sheets XSTAT, RSTAT): flags W1C, XERR/RERR
 *   the OR of the four error flags, read-only;
 * - the two interrupt lines, level (dtb IRQ_TYPE_LEVEL_HIGH; 12.5.2.3.13.3,
 *   12.5.2.3.13.4): XINT is high while a flag of XSTAT is set whose
 *   enable in XINTCTL is set (XINTCTL bit 7 enables XSTAT bit 6, XSTAFRM,
 *   bit 3 enables bit 7, XDMAERR; the others at the same bit), RINT the
 *   same from RSTAT/RINTCTL;
 * - pins as GPIO (sheets PFUNC, PDIR, PDOUT, PDIN, PDCLR): PDOUT holds the
 *   output data; a write at 0x1C (PDSET, the alias the PDOUT sheet names;
 *   TI Linux's DAVINCI_MCASP_PDSET_REG) sets PDOUT bits, at 0x20 (PDCLR)
 *   clears them; a pin with PFUNC = 1 and PDIR = 1 drives PDOUT on its
 *   qdev output "pin-out" n; PDIN (read at 0x1C) gives each pin's level: the
 *   driven PDOUT bit for a GPIO output, the qdev input "pin-in" n for an
 *   input.
 *
 * Not modelled (stored registers, each write logged under -d unimp):
 * clock and frame sync pins, polarities, widths, bit delays (XDATDLY,
 * RDATDLY) and divider adjust (CLKXADJ, BUSY bits), audio leaving or
 * entering the device (no audio backend: a transmitter's bits go only to
 * its loopback partner), DIT mode (XMOD 384: no slots run), loopback MODE,
 * unexpected frame sync (XSYNCERR), clock switching on a clock failure
 * (AMUTE, not on this device), XTDMSLOT/RTDMSLOT (read 0).
 *
 * The clock stop handshake with PSC0 LPSC 3 follows PWRIDLESYSCONFIG
 * IDLEMODE (12.5.2.3.9): GPIO in "clkstop-req", out "clkstop-ack"
 * (mcasp_idle_ok()).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/bitops.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/audio/ti-mcasp.h"
#include "migration/vmstate.h"

enum {
    A_PID = 0x000,
    A_PWRIDLESYSCONFIG = 0x004,
    A_PFUNC = 0x010,
    A_PDIR = 0x014,
    A_PDOUT = 0x018,
    A_PDIN = 0x01c,             /* read PDIN, write PDSET */
    A_PDCLR = 0x020,
    A_GBLCTL = 0x044,
    A_AMUTE = 0x048,
    A_DLBCTL = 0x04c,
    A_DITCTL = 0x050,
    A_RGBLCTL = 0x060,
    A_RMASK = 0x064,
    A_RFMT = 0x068,
    A_AFSRCTL = 0x06c,
    A_ACLKRCTL = 0x070,
    A_AHCLKRCTL = 0x074,
    A_RTDM = 0x078,
    A_RINTCTL = 0x07c,
    A_RSTAT = 0x080,
    A_RSLOT = 0x084,
    A_RCLKCHK = 0x088,
    A_PIDTCTL = 0x08c,
    A_XGBLCTL = 0x0a0,
    A_XMASK = 0x0a4,
    A_XFMT = 0x0a8,
    A_AFSXCTL = 0x0ac,
    A_ACLKXCTL = 0x0b0,
    A_AHCLKXCTL = 0x0b4,
    A_XTDM = 0x0b8,
    A_XINTCTL = 0x0bc,
    A_XSTAT = 0x0c0,
    A_XSLOT = 0x0c4,
    A_XCLKCHK = 0x0c8,
    A_XEVTCTL = 0x0cc,
    A_DIT = 0x100,              /* DITCSRA0-5, DITCSRB0-5, DITUDRA/B0-5 */
    A_SRCTL = 0x180,
    A_XBUF = 0x200,
    A_RBUF = 0x280,
    A_WFIFOCTL = 0x1000,
    A_WFIFOSTS = 0x1004,
    A_RFIFOCTL = 0x1008,
    A_RFIFOSTS = 0x100c,
};

#define MCASP_PID               0x44307b02u

/*
 * R/W fields per TI's sheet.
 * HW-VERIFY(audio): PFUNC, PDOUT, PDIN and PDCLR have AXR bits 3:0 only (16-31 of AXR read 0, not writable) while PDIR has AXR 15:0; TI: workbook sheet 156_MCASP0 gives AXR 3:0 for PFUNC/PDOUT/PDIN/PDCLR and 15:0 for PDIR, SRCTL0-15 for 16 serializers, TI's dtb serial-dir 16 entries; check: MCASP0: write PFUNC 0x02B00010 = 0x0000FFFF and read it back (model 0xF)
 */
#define PIN_MASK                0xfe00000fu /* PFUNC, PDOUT, PDIN, PDCLR */
#define PDIR_MASK               0xfe00ffffu
#define GBLCTL_R                0x0000001fu
#define GBLCTL_X                0x00001f00u
#define GBLCTL_XSRCLR           (1u << 10)

#define STAT_UNDRN              (1u << 0)   /* ROVRN in RSTAT */
#define STAT_SYNCERR            (1u << 1)
#define STAT_CKFAIL             (1u << 2)
#define STAT_TDMSLOT            (1u << 3)
#define STAT_LAST               (1u << 4)
#define STAT_DATA               (1u << 5)
#define STAT_STAFRM             (1u << 6)
#define STAT_DMAERR             (1u << 7)
#define STAT_ERR                (1u << 8)
#define STAT_W1C                0x000000f7u
#define STAT_ERRORS             (STAT_UNDRN | STAT_SYNCERR | STAT_CKFAIL | \
                                 STAT_DMAERR)

#define SRCTL_SRMOD             0x3u
#define SRCTL_RW                0xfu
#define SRCTL_XRDY              (1u << 4)
#define SRCTL_RRDY              (1u << 5)
#define SRMOD_INACTIVE          0
#define SRMOD_TX                1
#define SRMOD_RX                2
#define GBLCTL_RCLKRST          (1u << 0)
#define GBLCTL_RHCLKRST         (1u << 1)
#define GBLCTL_RSRCLR           (1u << 2)
#define GBLCTL_RSMRST           (1u << 3)
#define GBLCTL_RFRST            (1u << 4)
#define GBLCTL_XCLKRST          (1u << 8)
#define GBLCTL_XHCLKRST         (1u << 9)
#define GBLCTL_XSMRST           (1u << 11)
#define GBLCTL_XFRST            (1u << 12)
#define FMT_BUSEL               (1u << 3)   /* XBUSEL / RBUSEL */
#define FMT_RVRS                (1u << 15)  /* XRVRS / RRVRS */
#define ACLKXCTL_ASYNC          (1u << 6)
#define DLBCTL_DLBEN            (1u << 0)
#define DLBCTL_ORD              (1u << 1)
#define FIFOCTL_ENA             (1u << 16)
#define AHCLK_DIV               0xfffu      /* HCLKXDIV / HCLKRDIV */

#define XSLOT_RESET             0x17f       /* 383 */
#define FIFOCTL_RESET           0x1004u
#define FIFOCTL_RW              0x0001ffffu

static void mcasp_unimp(TIMcaspState *s, const char *reg, uint32_t val,
                        const char *what)
{
    qemu_log_mask(LOG_UNIMP, "ti-mcasp: mcasp%u: %s write 0x%08x stored; %s "
                  "not modelled\n", s->id, reg, val, what);
}

/* XINTCTL/RINTCTL bit n enables STAT bit n, but 7 enables 6 and 3 enables 7 */
static uint32_t mcasp_int_en(uint32_t intctl)
{
    return (intctl & 0x37) |
           ((intctl & (1u << 7)) ? STAT_STAFRM : 0) |
           ((intctl & (1u << 3)) ? STAT_DMAERR : 0);
}

static uint32_t mcasp_stat(uint32_t stat)
{
    /*
     * HW-VERIFY(audio): XTDMSLOT/RTDMSLOT read 0 while no slot counter runs (the model's XSLOT stays 17Fh, RSLOT 0); TI: sheet XSTAT/RSTAT say both "returns the LSB of XSLOT" and "0 Current TDM time slot is odd. 1 ... even", reset 0h with XSLOT's reset 17Fh (odd) and RSLOT's 0 (even): no reading fits both resets; check: on a board with MCASP0's LPSC on and GBLCTL 0, read 0x02B000C0 (XSTAT) and 0x02B00080 (RSTAT): bit 3 of each, and 0x02B000C4 (XSLOT)
     */
    return (stat & STAT_W1C & ~STAT_TDMSLOT) |
           ((stat & STAT_ERRORS) ? STAT_ERR : 0);
}

/*
 * The clock stop handshake (TRM 12.5.2.3.9 Table 12-383, sheet
 * PWRIDLESYSCONFIG IDLEMODE): PSC0 LPSC 3 raises "clkstop-req" before it
 * cuts the McASPs' clock and moves on once each McASP raises
 * "clkstop-ack". Force-idle (0) acknowledges at once, no-idle (1) never
 * (the LPSC waits), smart-idle (2, the reset value) once the McASP's own
 * needs allow; no wake-up path (12.5.2.3.9: no wakeup schema). The
 * acknowledge stays up until the request drops.
 *
 * HW-VERIFY(audio): smart-idle acknowledges only while both state machines are in reset (GBLCTL XSMRST and RSMRST 0) and neither interrupt line is raised, and IDLEMODE 3 (reserved) acts as smart-idle; TI: sheet PWRIDLESYSCONFIG: smart-idle follows the idle request "depending on the IP module's internal requirements", 3 reserved, which requirements not said; check: MCASP0 with LPSC 3 in Enable, GBLCTL 0x02B00044 = 0x800 (XSMRST): MDCTL_3 0x00400A0C = 2, PTCMD 0x00400120 = 1, read PTSTAT 0x00400128 (model 1, waiting) and MDSTAT_3 0x0040080C (model 3); GBLCTL = 0: MDSTAT_3 reads 2, PTSTAT 0
 */
static bool mcasp_idle_ok(TIMcaspState *s)
{
    switch (s->pwridlesysconfig & 0x3) {
    case 0:                     /* force-idle */
        return true;
    case 1:                     /* no-idle */
        return false;
    default:                    /* smart-idle; 3 reserved, taken as 2 */
        return !(s->gblctl & (GBLCTL_XSMRST | GBLCTL_RSMRST)) &&
               !(s->xstat & mcasp_int_en(s->xintctl)) &&
               !(s->rstat & mcasp_int_en(s->rintctl));
    }
}

static void mcasp_idle_eval(TIMcaspState *s)
{
    bool ack = s->cs_req && (s->cs_ack || mcasp_idle_ok(s));

    if (ack != s->cs_ack) {
        s->cs_ack = ack;
        qemu_set_irq(s->clkstop_ack, ack);
    }
}

static void mcasp_update_irq(TIMcaspState *s)
{
    qemu_set_irq(s->irq_tx, !!(s->xstat & mcasp_int_en(s->xintctl)));
    qemu_set_irq(s->irq_rx, !!(s->rstat & mcasp_int_en(s->rintctl)));
    mcasp_idle_eval(s);
}

/* the pins' levels: a GPIO output drives PDOUT, the others what comes in */
static uint32_t mcasp_pins(TIMcaspState *s)
{
    uint32_t drv = s->pfunc & s->pdir;

    /*
     * HW-VERIFY(audio): a pin that is an output in McASP function (PFUNC 0, PDIR 1: a clock, frame sync or serializer pin) reads in PDIN as the level from outside (the qdev input, 0 unless a board drives it), as no McASP function drives a pin in the model; TI: sheet PDIN gives the pin level whatever PFUNC and PDIR are set to, and its value after reset follows what drives the pins; check: MCASP0 with GBLCTL 0, PFUNC 0, PDIR AXR0 = 1, SRCTL0 DISMOD 3 (drive high): read PDIN 0x02B0001C bit 0 (1 means the serializer's inactive drive shows in PDIN)
     */
    return ((s->pdout & drv) | (s->pin_in & ~drv)) & PIN_MASK;
}

static void mcasp_update_pins(TIMcaspState *s)
{
    /* a pin no longer driven lets its output line fall to 0 */
    uint32_t lvl = s->pdout & s->pfunc & s->pdir & PIN_MASK;
    uint32_t chg = lvl ^ s->pin_level;

    for (int n = 0; n < TI_MCASP_NUM_PINS; n++) {
        if (chg & (1u << n)) {
            qemu_set_irq(s->pin_out[n], !!(lvl & (1u << n)));
        }
    }
    s->pin_level = lvl;
}

static void mcasp_pin_in(void *opaque, int n, int level)
{
    TIMcaspState *s = opaque;

    s->pin_in = deposit32(s->pin_in, n, 1, !!level);
}

static bool mcasp_any_xrdy(TIMcaspState *s)
{
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_XRDY) &&
            (s->srctl[i] & SRCTL_SRMOD) == SRMOD_TX) {
            return true;
        }
    }
    return false;
}

/* ---------------- the data path ---------------- */

/*
 * The audio time base: one tick of a virtual-clock timer per time slot.
 * AHCLK = AUXCLK / (HCLKDIV + 1), ACLK = AHCLK / (CLKDIV + 1), a divider
 * held in reset passing its input (sheet GBLCTL XHCLKRST/XCLKRST "passes
 * through its input as divide-by-1"); a slot lasts its slot size in ACLK
 * cycles.
 * HW-VERIFY(audio): an external AHCLK or ACLK (HCLKXM/CLKXM 0) runs at the rate the internal dividers would give from AUXCLK ("auxclk-hz", default 24.576 MHz), and an external frame sync (FSXM 0) comes at the internal one's rate; TI: the sheets say only that the clock or frame sync then comes from the pin (the board's codec sets the rate); check: none needed for software, a board's codec gives its own rate
 */
static uint32_t mcasp_slot_bits(uint32_t fmt)
{
    uint32_t ssz = extract32(fmt, 4, 4);

    /* XSSZ/RSSZ: 3, 5, ... 15 are 8, 12, ... 32 bits; the others reserved */
    return (ssz & 1) && ssz >= 3 ? (ssz + 1) * 2 : 32;
}

static bool mcasp_sync(TIMcaspState *s)
{
    return !(s->aclkxctl & ACLKXCTL_ASYNC);
}

/* the slots of a frame: XMOD/RMOD 0 burst (one), 2-32 TDM, else none */
static uint32_t mcasp_nslots(uint32_t fsctl)
{
    uint32_t mod = extract32(fsctl, 7, 9);

    return mod == 0 ? 1 : (mod >= 2 && mod <= 32) ? mod : 0;
}

static int64_t mcasp_slot_ns(TIMcaspState *s, bool rx)
{
    uint64_t hz = MAX(s->auxclk_hz, 1);
    uint32_t hctl = rx ? s->ahclkrctl : s->ahclkxctl;
    uint32_t ctl = rx ? s->aclkrctl : s->aclkxctl;

    if (s->gblctl & (rx ? GBLCTL_RHCLKRST : GBLCTL_XHCLKRST)) {
        hz /= (hctl & 0xfff) + 1;
    }
    if (s->gblctl & (rx ? GBLCTL_RCLKRST : GBLCTL_XCLKRST)) {
        hz /= (ctl & 0x1f) + 1;
    }
    hz = MAX(hz, 1);
    return MAX(1, muldiv64(mcasp_slot_bits(rx ? s->rfmt : s->xfmt),
                           NANOSECONDS_PER_SECOND, hz));
}

/*
 * The transmit frame sync generator runs (XFRST) for the transmitter, and
 * in synchronous mode (ASYNC 0) for the receiver too (sheet ACLKXCTL
 * ASYNC: "transmit clock and frame sync provides the source for both").
 */
static bool mcasp_xclock_on(TIMcaspState *s)
{
    return (s->gblctl & GBLCTL_XFRST) && mcasp_nslots(s->afsxctl) &&
           ((s->gblctl & GBLCTL_XSMRST) ||
            (mcasp_sync(s) && (s->gblctl & GBLCTL_RSMRST)));
}

static bool mcasp_rclock_on(TIMcaspState *s)
{
    return !mcasp_sync(s) && (s->gblctl & GBLCTL_RFRST) &&
           (s->gblctl & GBLCTL_RSMRST) && mcasp_nslots(s->afsrctl);
}

static void mcasp_update_clocks(TIMcaspState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (mcasp_xclock_on(s)) {
        if (!timer_pending(s->xtimer)) {
            s->xnext = now + mcasp_slot_ns(s, false);
            timer_mod(s->xtimer, s->xnext);
        }
    } else {
        timer_del(s->xtimer);
        s->xpos = -1;
    }
    if (mcasp_rclock_on(s)) {
        if (!timer_pending(s->rtimer)) {
            s->rnext = now + mcasp_slot_ns(s, true);
            timer_mod(s->rtimer, s->rnext);
        }
    } else {
        timer_del(s->rtimer);
        if (!mcasp_sync(s) || !mcasp_xclock_on(s)) {
            s->rpos = -1;
        }
    }
    if ((s->gblctl & (GBLCTL_XFRST | GBLCTL_XSMRST)) ==
        (GBLCTL_XFRST | GBLCTL_XSMRST) && !mcasp_nslots(s->afsxctl)) {
        qemu_log_mask(LOG_UNIMP, "ti-mcasp: mcasp%u: XMOD %u (DIT or "
                      "reserved): no slots run, no data moves\n", s->id,
                      extract32(s->afsxctl, 7, 9));
    }
}

/* the pad value of a word (XPAD/RPAD, XPBIT/RPBIT of XFMT/RFMT) */
static uint32_t mcasp_pad(uint32_t fmt, uint32_t w)
{
    switch (extract32(fmt, 13, 2)) {
    case 1:
        return ~0u;
    case 2:
        return (w >> extract32(fmt, 8, 5)) & 1 ? ~0u : 0;
    default:
        return 0;
    }
}

/*
 * Transmit format unit (12.5.2.3.5.1): mask and pad, rotate right by
 * 4 XROT, bit reverse (XRVRS); the serializer then shifts out bit 0 first,
 * one slot's worth of bits.
 */
static uint32_t mcasp_tx_format(TIMcaspState *s, uint32_t w)
{
    uint32_t m = s->xmask;

    w = (w & m) | (mcasp_pad(s->xfmt, w) & ~m);
    w = ror32(w, 4 * (s->xfmt & 7));
    if (s->xfmt & FMT_RVRS) {
        w = revbit32(w);
    }
    return w;
}

/*
 * Receive format unit (12.5.2.3.5.2), the other way: the bits of a slot
 * shift in from the top (the first at bit 32 - slot size, the last at
 * 31), then bit reverse (RRVRS), rotate right by 4 RROT, mask and pad.
 */
static uint32_t mcasp_rx_format(TIMcaspState *s, uint32_t stream)
{
    uint32_t bits = mcasp_slot_bits(s->rfmt);
    uint32_t w = bits == 32 ? stream : stream << (32 - bits);
    uint32_t m = s->rmask;

    if (s->rfmt & FMT_RVRS) {
        w = revbit32(w);
    }
    w = ror32(w, 4 * (s->rfmt & 7));
    return (w & m) | (mcasp_pad(s->rfmt, w) & ~m);
}

static uint32_t mcasp_bits_mask(uint32_t bits)
{
    return bits >= 32 ? ~0u : (1u << bits) - 1;
}

static bool mcasp_slot_active(uint32_t n, uint32_t slot, uint32_t tdm)
{
    return n == 1 || (slot < 32 && ((tdm >> slot) & 1));
}

static bool mcasp_any_rrdy(TIMcaspState *s)
{
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_RRDY) &&
            (s->srctl[i] & SRCTL_SRMOD) == SRMOD_RX) {
            return true;
        }
    }
    return false;
}

/*
 * A word for the transmit serializers through the DATA port (from the
 * host or the AFIFO): "the MCASP automatically cycles through the active
 * slot transmitting serializers" in increasing order (12.5.2.3.11.1.3):
 * the lowest transmitter whose XRDY is set. With none left the word is one
 * too many: XDMAERR (12.5.2.3.16.3), the word dropped.
 */
static void mcasp_dat_tx_word(TIMcaspState *s, uint32_t w)
{
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_SRMOD) == SRMOD_TX &&
            (s->srctl[i] & SRCTL_XRDY)) {
            s->xrbuf[i] = w;
            s->srctl[i] &= ~SRCTL_XRDY;
            if (!mcasp_any_xrdy(s)) {
                s->xstat &= ~STAT_DATA;
            }
            return;
        }
    }
    s->xstat |= STAT_DMAERR;
    qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port write "
                  "0x%08x with no transmit serializer ready: XDMAERR\n",
                  s->id, w);
}

/* the next word of the receive serializers (12.5.2.3.11.1.3, .16.4) */
static uint32_t mcasp_dat_rx_word(TIMcaspState *s)
{
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_SRMOD) == SRMOD_RX &&
            (s->srctl[i] & SRCTL_RRDY)) {
            s->srctl[i] &= ~SRCTL_RRDY;
            if (!mcasp_any_rrdy(s)) {
                s->rstat &= ~STAT_DATA;
            }
            return s->xrbuf[i];
        }
    }
    s->rstat |= STAT_DMAERR;
    qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port read with "
                  "no receive serializer ready: RDMAERR\n", s->id);
    return 0;
}

/*
 * The Write FIFO (12.5.2.3.12.1): it serves the McASP's transmit request
 * with WNUMDMA words once it holds that many, and asks the host (AXEVT to
 * the PDMA) for WNUMEVT words whenever it has room for them and the last
 * request's words have all come.
 */
static void mcasp_wfifo_service(TIMcaspState *s)
{
    uint32_t num = s->wfifoctl & 0xff;
    uint32_t evt = extract32(s->wfifoctl, 8, 8);

    if (!(s->wfifoctl & FIFOCTL_ENA)) {
        return;
    }
    if (s->xmreq && num && s->wlvl >= num) {
        s->xmreq = false;
        for (uint32_t k = 0; k < num; k++) {
            mcasp_dat_tx_word(s, s->wfifo[s->whead]);
            s->whead = (s->whead + 1) % TI_MCASP_AFIFO_WORDS;
            s->wlvl--;
        }
    }
    if (!s->wev_left && evt && TI_MCASP_AFIFO_WORDS - s->wlvl >= evt) {
        s->wev_left = evt;
        qemu_irq_pulse(s->dma_tx);
    }
}

/* the Read FIFO (12.5.2.3.12.2), the other way round */
static void mcasp_rfifo_service(TIMcaspState *s)
{
    uint32_t num = s->rfifoctl & 0xff;
    uint32_t evt = extract32(s->rfifoctl, 8, 8);

    if (!(s->rfifoctl & FIFOCTL_ENA)) {
        return;
    }
    if (s->rmreq && num && TI_MCASP_AFIFO_WORDS - s->rlvl >= num) {
        s->rmreq = false;
        for (uint32_t k = 0; k < num; k++) {
            uint32_t w = mcasp_dat_rx_word(s);

            s->rfifo[(s->rhead + s->rlvl) % TI_MCASP_AFIFO_WORDS] = w;
            s->rlvl++;
        }
    }
    if (!s->rev_left && evt && s->rlvl >= evt) {
        s->rev_left = evt;
        qemu_irq_pulse(s->dma_rx);
    }
}

/*
 * The McASP's transmit DMA request (XEVTCTL XDATDMA 0, 12.5.2.3.14):
 * to the AFIFO when the Write FIFO is on, else straight to the PDMA,
 * one pulse per request: a new transfer raises a new DMA request even while
 * XDATA is still set from the one before (12.5.2.3.11.1.1).
 */
static void mcasp_tx_request(TIMcaspState *s)
{
    if (s->xevtctl & 1) {
        return;
    }
    if (s->wfifoctl & FIFOCTL_ENA) {
        s->xmreq = true;
        mcasp_wfifo_service(s);
    } else {
        qemu_irq_pulse(s->dma_tx);
    }
}

static void mcasp_rx_request(TIMcaspState *s)
{
    if (s->pidtctl & 1) {
        return;
    }
    if (s->rfifoctl & FIFOCTL_ENA) {
        s->rmreq = true;
        mcasp_rfifo_service(s);
    } else {
        qemu_irq_pulse(s->dma_rx);
    }
}

/*
 * One transmit time slot (12.5.2.3.11.1.1, 12.5.2.3.16.1): in an active
 * slot each transmitter moves XRBUFn to its shift register through the
 * format unit and sets XRDY; one whose XRBUFn was not written since the
 * last move underruns (XUNDRN) and shifts zeros. XDATA, XLAST on the last
 * slot of a TDM frame, and the DMA request follow.
 * HW-VERIFY(audio): in burst mode (XMOD 0) XLAST is never set; TI: sheet XSTAT XLAST is set with XDATA when the slot is a frame's last (the single slot of a burst frame not covered); check: MCASP0 burst mode, one transmitter fed by the CPU: read XSTAT bit 4 after a word goes out
 */
static void mcasp_tx_slot(TIMcaspState *s, uint32_t slot, uint32_t n)
{
    bool moved = false;

    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        s->xrsr[i] = 0;
    }
    if (!(s->gblctl & GBLCTL_XSRCLR) ||
        !mcasp_slot_active(n, slot, s->xtdm)) {
        return;
    }
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_SRMOD) != SRMOD_TX) {
            continue;
        }
        if (s->srctl[i] & SRCTL_XRDY) {
            s->xstat |= STAT_UNDRN;
        } else {
            s->xrsr[i] = mcasp_tx_format(s, s->xrbuf[i]) &
                         mcasp_bits_mask(mcasp_slot_bits(s->xfmt));
        }
        s->srctl[i] |= SRCTL_XRDY;
        moved = true;
    }
    if (moved) {
        s->xstat |= STAT_DATA;
        if (n > 1 && slot == n - 1) {
            s->xstat |= STAT_LAST;
        }
        mcasp_tx_request(s);
    }
}

/*
 * What receive serializer @i shifts in during a slot, bit 0 first: in
 * loopback (DLBCTL DLBEN, 12.5.2.3.15) its partner transmitter's bits (ORD
 * 1: even serializer N transmits to odd N + 1; ORD 0: odd N + 1 to even
 * N), else its AXR pin's level for every bit (no audio source outside).
 * HW-VERIFY(audio): in loopback a receiver whose partner is not a transmitter, or a slot the transmitter leaves inactive, receives all zeros; TI: 12.5.2.3.15 pairs the serializers and says they "must be programmed properly", silent otherwise; check: MCASP0 DLBEN 1 ORD 1 with AXR1 a receiver and AXR0 inactive: RBUF1 after one slot
 */
static uint32_t mcasp_rx_stream(TIMcaspState *s, int i)
{
    if (s->dlbctl & DLBCTL_DLBEN) {
        int p = (s->dlbctl & DLBCTL_ORD) ? i - 1 : i + 1;

        if ((s->dlbctl & DLBCTL_ORD) ? (i & 1) : !(i & 1)) {
            if (p >= 0 && p < TI_MCASP_NUM_SER &&
                (s->srctl[p] & SRCTL_SRMOD) == SRMOD_TX) {
                return s->xrsr[p];
            }
        }
        return 0;
    }
    return (s->pin_in >> i) & 1 ? ~0u : 0;
}

/*
 * One receive time slot (12.5.2.3.11.1.2, 12.5.2.3.16.2): each receiver
 * moves its shift register through the format unit into XRBUFn and sets
 * RRDY; one whose RBUFn was not read since overruns (ROVRN) and the old
 * word is lost. RDATA, RLAST and the DMA request follow.
 */
static void mcasp_rx_slot(TIMcaspState *s, uint32_t slot, uint32_t n)
{
    bool moved = false;

    if (!(s->gblctl & GBLCTL_RSRCLR) ||
        !mcasp_slot_active(n, slot, s->rtdm)) {
        return;
    }
    for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
        if ((s->srctl[i] & SRCTL_SRMOD) != SRMOD_RX) {
            continue;
        }
        if (s->srctl[i] & SRCTL_RRDY) {
            s->rstat |= STAT_UNDRN;
        }
        s->xrbuf[i] = mcasp_rx_format(s, mcasp_rx_stream(s, i) &
                          mcasp_bits_mask(mcasp_slot_bits(s->rfmt)));
        s->srctl[i] |= SRCTL_RRDY;
        moved = true;
    }
    if (moved) {
        s->rstat |= STAT_DATA;
        if (n > 1 && slot == n - 1) {
            s->rstat |= STAT_LAST;
        }
        mcasp_rx_request(s);
    }
}

static void mcasp_rearm(QEMUTimer *t, int64_t *next, int64_t period)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    /* a host that fell behind loses slots rather than running them late */
    *next += period;
    if (*next <= now) {
        *next = now + period;
    }
    timer_mod(t, *next);
}

/* the transmit clock's slot tick (and the receiver's in synchronous mode) */
static void mcasp_xtick(void *opaque)
{
    TIMcaspState *s = opaque;
    uint32_t n = mcasp_nslots(s->afsxctl);

    if (!mcasp_xclock_on(s)) {
        return;
    }
    s->xpos = (s->xpos < 0 || s->xpos + 1 >= n) ? 0 : s->xpos + 1;
    if (s->gblctl & GBLCTL_XSMRST) {
        if (s->xpos == 0) {
            s->xstat |= STAT_STAFRM;
        }
        mcasp_tx_slot(s, s->xpos, n);
    }
    if (mcasp_sync(s) && (s->gblctl & GBLCTL_RSMRST)) {
        s->rpos = s->xpos;
        if (s->rpos == 0) {
            s->rstat |= STAT_STAFRM;
        }
        mcasp_rx_slot(s, s->rpos, n);
    }
    mcasp_update_irq(s);
    mcasp_rearm(s->xtimer, &s->xnext, mcasp_slot_ns(s, false));
}

static void mcasp_rtick(void *opaque)
{
    TIMcaspState *s = opaque;
    uint32_t n = mcasp_nslots(s->afsrctl);

    if (!mcasp_rclock_on(s)) {
        return;
    }
    s->rpos = (s->rpos < 0 || s->rpos + 1 >= n) ? 0 : s->rpos + 1;
    if (s->rpos == 0) {
        s->rstat |= STAT_STAFRM;
    }
    mcasp_rx_slot(s, s->rpos, n);
    mcasp_update_irq(s);
    mcasp_rearm(s->rtimer, &s->rnext, mcasp_slot_ns(s, true));
}

/*
 * The DATA port (MCASPn_DMA; 12.5.2.3.11.1.3): one address for every
 * serializer, a write for the transmitters (through the Write FIFO when
 * it is on), a read for the receivers (through the Read FIFO).
 * HW-VERIFY(audio): every offset of the 4 KiB DATA window is the one port and each access of any width is one 32-bit word (a narrower write zero-extended, a 64-bit access two words); TI: Table 10-216 gives the FIFO address 02B08000h, 12.5.2.3.11.1.3 "always write to the same ... address", widths not said; check: MCASP0 with one transmitter and the WFIFO on: write 0x02B08004 then read WFIFOSTS (1 means any offset is the port)
 * HW-VERIFY(audio): a write to a full Write FIFO is dropped with no error flag, and a read of an empty Read FIFO returns 0 with no error flag; TI: 12.5.2.3.12.1 "excess data will be discarded", the empty read silent; check: MCASP0 with WENA 1 and the transmitter in reset: write 65 words, read WFIFOSTS (40h) and XSTAT (XDMAERR 0)
 */
static uint64_t mcasp_dat_read(void *opaque, hwaddr addr, unsigned size)
{
    TIMcaspState *s = opaque;
    uint32_t v = 0;

    if (s->rfmt & FMT_BUSEL) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port read "
                      "ignored: RFMT RBUSEL 1 (the CFG port reads)\n", s->id);
        return 0;
    }
    if (s->rfifoctl & FIFOCTL_ENA) {
        if (s->rlvl) {
            v = s->rfifo[s->rhead];
            s->rhead = (s->rhead + 1) % TI_MCASP_AFIFO_WORDS;
            s->rlvl--;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port "
                          "read of an empty Read FIFO\n", s->id);
        }
        if (s->rev_left) {
            s->rev_left--;
        }
        mcasp_rfifo_service(s);
    } else if (!(s->gblctl & GBLCTL_RSRCLR)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port read "
                      "with the receive serializers cleared (RSRCLR 0)\n",
                      s->id);
    } else {
        v = mcasp_dat_rx_word(s);
    }
    mcasp_update_irq(s);
    return v;
}

static void mcasp_dat_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIMcaspState *s = opaque;
    uint32_t w = val;

    if (s->xfmt & FMT_BUSEL) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port write "
                      "0x%08x ignored: XFMT XBUSEL 1 (the CFG port writes)\n",
                      s->id, w);
        return;
    }
    if (s->wfifoctl & FIFOCTL_ENA) {
        if (s->wlvl < TI_MCASP_AFIFO_WORDS) {
            s->wfifo[(s->whead + s->wlvl) % TI_MCASP_AFIFO_WORDS] = w;
            s->wlvl++;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port "
                          "write 0x%08x to a full Write FIFO dropped\n",
                          s->id, w);
        }
        if (s->wev_left) {
            s->wev_left--;
        }
        mcasp_wfifo_service(s);
    } else if (!(s->gblctl & GBLCTL_XSRCLR)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: DATA port write "
                      "0x%08x with the transmit serializers cleared "
                      "(XSRCLR 0) dropped\n", s->id, w);
    } else {
        mcasp_dat_tx_word(s, w);
    }
    mcasp_update_irq(s);
}

static const MemoryRegionOps mcasp_dat_ops = {
    .read = mcasp_dat_read,
    .write = mcasp_dat_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

/* WENA/RENA 1 to 0 flush the FIFO (sheets WFIFOCTL, RFIFOCTL) */
static void mcasp_set_wfifoctl(TIMcaspState *s, uint32_t v)
{
    uint32_t old = s->wfifoctl;

    s->wfifoctl = v;
    if (!(v & FIFOCTL_ENA)) {
        s->wlvl = s->whead = s->wev_left = 0;
        s->xmreq = false;
    } else if (!(old & FIFOCTL_ENA)) {
        /* enabling the WFIFO raises a transmit DMA request at once
         * (12.5.2.3.12.1) */
        mcasp_wfifo_service(s);
    }
}

static void mcasp_set_rfifoctl(TIMcaspState *s, uint32_t v)
{
    s->rfifoctl = v;
    if (!(v & FIFOCTL_ENA)) {
        s->rlvl = s->rhead = s->rev_left = 0;
        s->rmreq = false;
    }
}

/* ------------ clock failure detection (12.5.2.3.16.6) ------------ */

/*
 * HW-VERIFY(audio): the interface clock the check counts is 250 MHz (MCASPn_VBUSP_CLK, MAIN SYSCLK0 / 2); TI: 5.5.24.2 points to 5.4.3 (clock inputs), the model's DMSC clock table (ti-dmsc-j784s4-sysclk.c.inc) has MCASPn_VBUSP_CLK on MAIN SYSCLK0 with a fixed divide-by-2, no rate in the McASP chapter; check: MCASP0 with AHCLKXCTL 8005h, XCLKCHK 0x00FF0004, GBLCTL 200h: XCNT (0x02B000C8 bits 31:24) after 8 us (model 7Ah = 122 at AUXCLK 24.576 MHz)
 * HW-VERIFY(audio): the check runs only while the high-frequency divider is out of reset (XHCLKRST/RHCLKRST 1), each measurement 32 AHCLK periods after a change of XCLKCHK, AHCLKXCTL, the divider or a W1C of XCKFAIL; TI: 12.5.2.3.16.6.2 needs the high-frequency serial clock divider out of reset for the transmit check to work, and the counter runs without pause; 12.5.2.3.16.6.1 expects an error at first, before any measurement has completed; check: MCASP0 after reset (XCLKCHK 0, GBLCTL 0): XSTAT 0x02B000C0 bit 2 (model 0), then GBLCTL 200h: bit 2 after 2 us (model 1: XCNT FFh > XMAX 0)
 * HW-VERIFY(audio): an AHCLK from the pin (HCLKXM/HCLKRM 0) is measured at the rate the internal divider would give, as the time base assumes for an external clock (mcasp_slot_ns()); TI: 12.5.2.3.16.6 counts whatever AHCLK comes in, its rate is the board's; check: none needed for software, a board's codec gives its own rate
 */
static uint64_t mcasp_chk_ahclk_div(TIMcaspState *s, bool tx)
{
    return ((tx ? s->ahclkxctl : s->ahclkrctl) & AHCLK_DIV) + 1;
}

static void mcasp_chk_arm(TIMcaspState *s, bool tx)
{
    QEMUTimer *t = tx ? s->xchk : s->rchk;
    bool hrun = s->gblctl & (tx ? GBLCTL_XHCLKRST : GBLCTL_RHCLKRST);
    uint64_t ns;

    if (!hrun || !s->sysclk_hz || !s->auxclk_hz) {
        timer_del(t);
        return;
    }
    ns = muldiv64(32 * mcasp_chk_ahclk_div(s, tx), NANOSECONDS_PER_SECOND,
                  s->auxclk_hz);
    timer_mod(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + MAX(ns, 1));
}

static void mcasp_chk_measure(TIMcaspState *s, bool tx)
{
    uint32_t chk = tx ? s->xclkchk : s->rclkchk;
    uint32_t ps = MIN(extract32(chk, 0, 4), 8);
    uint32_t min = extract32(chk, 8, 8), max = extract32(chk, 16, 8);
    /* interface clocks per 32 AHCLK periods, prescaled */
    uint64_t cnt = muldiv64(32 * mcasp_chk_ahclk_div(s, tx), s->sysclk_hz,
                            MAX(s->auxclk_hz, 1)) >> ps;

    /*
     * HW-VERIFY(audio): a count above 255 shows as FFh in XCNT/RCNT (the 8-bit counter stops) and fails against any XMAX; TI: 12.5.2.3.16.6.2 Figure 12-352 (8-bit counter, "Counter>XMAX?"), silent on overflow; check: MCASP0 with AHCLKXCTL 8005h, XCLKCHK 0x00FF0000 (XPS 0: 1953 counts), GBLCTL 200h: XCNT 0x02B000C8 bits 31:24 after 8 us (model FFh) and XSTAT bit 2 (model 1)
     */
    if (tx) {
        s->xcnt = MIN(cnt, 255);
    } else {
        s->rcnt = MIN(cnt, 255);
    }
    if (cnt < min || cnt > max) {
        if (tx) {
            s->xstat |= STAT_CKFAIL;
        } else {
            s->rstat |= STAT_CKFAIL;
        }
        mcasp_update_irq(s);
    }
}

static void mcasp_xchk(void *opaque)
{
    mcasp_chk_measure(opaque, true);
}

static void mcasp_rchk(void *opaque)
{
    mcasp_chk_measure(opaque, false);
}

static void mcasp_set_gblctl(TIMcaspState *s, uint32_t val)
{
    uint32_t old = s->gblctl;

    s->gblctl = val & (GBLCTL_R | GBLCTL_X);
    /*
     * HW-VERIFY(audio): a GBLCTL bit reads back at once after the write (latched), with no serial clock running in the model; TI: sheet GBLCTL: bits 12-8 are latched on ACLKX and bits 4-0 on ACLKR; 12.5.2.3.8: setting the software reset bits needs a running serial clock; check: MCASP0 with AUXCLK off (TISCI device 265 clock 0 gated) and ACLKXCTL CLKXM 1, write XGBLCTL 0x02B000A0 = 0x100 (XCLKRST) and read GBLCTL 0x02B00044: 0x100 means the model is right, 0 means the bit waits for a clock
     */
    if (!(old & GBLCTL_XSRCLR) && (s->gblctl & GBLCTL_XSRCLR)) {
        /* serializers out of reset: XBUF empty (sheet GBLCTL XSRCLR) */
        for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
            if ((s->srctl[i] & SRCTL_SRMOD) == SRMOD_TX) {
                s->srctl[i] |= SRCTL_XRDY;
            }
        }
        s->xstat |= STAT_DATA;
        mcasp_tx_request(s);
    } else if ((old & GBLCTL_XSRCLR) && !(s->gblctl & GBLCTL_XSRCLR)) {
        /* XSRCLR back to 0 clears XRDY (sheet SRCTL0) */
        for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
            s->srctl[i] &= ~SRCTL_XRDY;
        }
        s->xmreq = false;
    }
    if ((old & GBLCTL_RSRCLR) && !(s->gblctl & GBLCTL_RSRCLR)) {
        /* RSRCLR to 0 empties the receive buffers (sheet GBLCTL RSRCLR) */
        for (int i = 0; i < TI_MCASP_NUM_SER; i++) {
            s->srctl[i] &= ~SRCTL_RRDY;
        }
        s->rmreq = false;
    }
    mcasp_update_clocks(s);
    if ((old ^ s->gblctl) & GBLCTL_XHCLKRST) {
        mcasp_chk_arm(s, true);
    }
    if ((old ^ s->gblctl) & GBLCTL_RHCLKRST) {
        mcasp_chk_arm(s, false);
    }
    mcasp_update_irq(s);
}

static uint32_t mcasp_read_word(TIMcaspState *s, hwaddr off)
{
    switch (off) {
    case A_PID:
        return MCASP_PID;
    case A_PWRIDLESYSCONFIG:
        return s->pwridlesysconfig;
    case A_PFUNC:
        return s->pfunc;
    case A_PDIR:
        return s->pdir;
    case A_PDOUT:
        return s->pdout;
    case A_PDIN:
        return mcasp_pins(s);
    case A_PDCLR:
        /*
         * HW-VERIFY(audio): PDCLR reads 0; TI: sheet PDCLR R/W, reset 0h, a write-only alias of PDOUT (what a read returns not said); the PDOUT sheet: PDOUT, PDSET and PDCLR share one set of output bits; check: MCASP0: write PDOUT 0x02B00018 = 1, read PDCLR 0x02B00020 (model 0; 1 means a read gives PDOUT)
         */
        return 0;
    case A_GBLCTL:
    case A_RGBLCTL:
    case A_XGBLCTL:
        return s->gblctl;
    case A_AMUTE:
        return s->amute;
    case A_DLBCTL:
        return s->dlbctl;
    case A_DITCTL:
        return s->ditctl;
    case A_RMASK:
        return s->rmask;
    case A_RFMT:
        return s->rfmt;
    case A_AFSRCTL:
        return s->afsrctl;
    case A_ACLKRCTL:
        return s->aclkrctl;
    case A_AHCLKRCTL:
        return s->ahclkrctl;
    case A_RTDM:
        return s->rtdm;
    case A_RINTCTL:
        return s->rintctl;
    case A_RSTAT:
        return mcasp_stat(s->rstat);
    case A_RSLOT:
        return (s->gblctl & GBLCTL_RSMRST) && s->rpos >= 0 ? s->rpos : 0;
    case A_RCLKCHK:
        return s->rclkchk | (s->rcnt << 24);
    case A_PIDTCTL:
        return s->pidtctl;
    case A_XMASK:
        return s->xmask;
    case A_XFMT:
        return s->xfmt;
    case A_AFSXCTL:
        return s->afsxctl;
    case A_ACLKXCTL:
        return s->aclkxctl;
    case A_AHCLKXCTL:
        return s->ahclkxctl;
    case A_XTDM:
        return s->xtdm;
    case A_XINTCTL:
        return s->xintctl;
    case A_XSTAT:
        return mcasp_stat(s->xstat);
    case A_XSLOT:
        return (s->gblctl & GBLCTL_XSMRST) && s->xpos >= 0 ? s->xpos
                                                          : XSLOT_RESET;
    case A_XCLKCHK:
        return s->xclkchk | (s->xcnt << 24);
    case A_XEVTCTL:
        return s->xevtctl;
    case A_WFIFOCTL:
        return s->wfifoctl;
    case A_RFIFOCTL:
        return s->rfifoctl;
    case A_WFIFOSTS:
        return s->wlvl;
    case A_RFIFOSTS:
        return s->rlvl;
    }
    if (off >= A_DIT && off < A_DIT + 4 * TI_MCASP_DIT_WORDS) {
        return s->dit[(off - A_DIT) / 4];
    }
    if (off >= A_SRCTL && off < A_SRCTL + 4 * TI_MCASP_NUM_SER) {
        uint32_t v = s->srctl[(off - A_SRCTL) / 4];

        switch (v & SRCTL_SRMOD) {
        case SRMOD_TX:
            return v & (SRCTL_RW | SRCTL_XRDY);
        case SRMOD_RX:
            return v & (SRCTL_RW | SRCTL_RRDY);
        default:
            return v & SRCTL_RW;
        }
    }
    if (off >= A_XBUF && off < A_XBUF + 4 * TI_MCASP_NUM_SER) {
        return s->xrbuf[(off - A_XBUF) / 4];
    }
    /*
     * HW-VERIFY(audio): XBUFn and RBUFn read and write the same word, XRBUFn; TI: 12.5.2.3.11.1.4: serializer n's XRBUFn appears as MCASP_XBUFn when it transmits and as MCASP_RBUFn when it receives, the workbook lists both as R/W with reset 0; check: MCASP0 with SRCTL0 0 (inactive), GBLCTL 0, XFMT 8 (XBUSEL 1): write XBUF0 0x02B00200 = 0x12345678, read RBUF0 0x02B00280 (model 0x12345678)
     * HW-VERIFY(audio): a CFG read of RBUFn with RBUSEL 0 returns the buffer and leaves RRDY set; TI: sheet RFMT RBUSEL 0: configuration-bus reads of XRBUF[n] have no effect (what the read returns not said); check: MCASP0 receiving in loopback with RBUSEL 0: read RBUF1 0x02B00284 and SRCTL1 0x02B00184 bit 5
     */
    if (off >= A_RBUF && off < A_RBUF + 4 * TI_MCASP_NUM_SER) {
        unsigned n = (off - A_RBUF) / 4;

        if ((s->rfmt & FMT_BUSEL) && (s->srctl[n] & SRCTL_RRDY)) {
            s->srctl[n] &= ~SRCTL_RRDY;
            if (!mcasp_any_rrdy(s)) {
                s->rstat &= ~STAT_DATA;
                mcasp_update_irq(s);
            }
        }
        return s->xrbuf[n];
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: read of reserved "
                  "offset 0x%" HWADDR_PRIx "\n", s->id, off);
    return 0;
}

/* store the R/W bits @rw of the written byte lanes @be */
static void st(uint32_t *r, uint32_t v, uint32_t be, uint32_t rw)
{
    *r = (*r & ~(be & rw)) | (v & be & rw);
}

static void mcasp_write_word(TIMcaspState *s, hwaddr off, uint32_t v,
                             uint32_t be)
{
    uint32_t w;

    switch (off) {
    case A_PID:
    case A_RSLOT:
    case A_XSLOT:
    case A_WFIFOSTS:
    case A_RFIFOSTS:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: write to "
                      "read-only offset 0x%" HWADDR_PRIx "\n", s->id, off);
        return;
    case A_PWRIDLESYSCONFIG:
        st(&s->pwridlesysconfig, v, be, 0x3f);
        mcasp_idle_eval(s);
        return;
    case A_PFUNC:
        st(&s->pfunc, v, be, PIN_MASK);
        mcasp_update_pins(s);
        return;
    case A_PDIR:
        st(&s->pdir, v, be, PDIR_MASK);
        mcasp_update_pins(s);
        return;
    case A_PDOUT:
        st(&s->pdout, v, be, PIN_MASK);
        mcasp_update_pins(s);
        return;
    case A_PDIN:
        /*
         * HW-VERIFY(audio): a write at 0x1C is PDSET (1 sets the PDOUT bit) and the PDIN pin levels are not writable; TI: the PDOUT sheet names the alias PDSET ("writing a 1 to a bit in PDSET sets the corresponding bit in PDOUT") without its offset, the workbook has PDIN R/W at 0x1C and no PDSET; TI Linux 11.02.18 davinci-mcasp.h DAVINCI_MCASP_PDSET_REG 0x1c; check: MCASP0: write PDOUT 0x02B00018 = 0, write 0x02B0001C = 1, read PDOUT (model 1)
         */
        s->pdout |= v & be & PIN_MASK;
        mcasp_update_pins(s);
        return;
    case A_PDCLR:
        s->pdout &= ~(v & be & PIN_MASK);
        mcasp_update_pins(s);
        return;
    case A_GBLCTL:
        w = s->gblctl;
        st(&w, v, be, GBLCTL_R | GBLCTL_X);
        mcasp_set_gblctl(s, w);
        return;
    case A_RGBLCTL:
        w = s->gblctl;
        st(&w, v, be, GBLCTL_R);
        mcasp_set_gblctl(s, w);
        return;
    case A_XGBLCTL:
        w = s->gblctl;
        st(&w, v, be, GBLCTL_X);
        mcasp_set_gblctl(s, w);
        return;
    case A_AMUTE:
        st(&s->amute, v, be, 0x1fef);
        mcasp_unimp(s, "AMUTE", v, "AMUTE (not on this device, 12.5.2.1.2)");
        return;
    case A_DLBCTL:
        st(&s->dlbctl, v, be, 0xf);
        mcasp_unimp(s, "DLBCTL", v, "MODE (loopback runs on the TX "
                    "clock and frame sync only)");
        return;
    case A_DITCTL:
        st(&s->ditctl, v, be, 0xd);
        mcasp_unimp(s, "DITCTL", v, "DIT mode");
        return;
    case A_RMASK:
        st(&s->rmask, v, be, 0xffffffff);
        mcasp_unimp(s, "RMASK", v, "a receive source other than loopback "
                    "or the AXR pin level");
        return;
    case A_RFMT:
        st(&s->rfmt, v, be, 0x3ffff);
        mcasp_unimp(s, "RFMT", v, "RDATDLY (bit delay)");
        return;
    case A_AFSRCTL:
        st(&s->afsrctl, v, be, 0xff93);
        mcasp_unimp(s, "AFSRCTL", v, "frame sync width, polarity and pin");
        mcasp_update_clocks(s);
        return;
    case A_ACLKRCTL:
        st(&s->aclkrctl, v, be, 0xfffcffbf);
        mcasp_unimp(s, "ACLKRCTL", v, "clock polarity, pin and adjust "
                    "(the divider sets the slot rate)");
        return;
    case A_AHCLKRCTL:
        st(&s->ahclkrctl, v, be, 0xfffccfff);
        mcasp_unimp(s, "AHCLKRCTL", v, "clock polarity, pin and adjust "
                    "(the divider sets the slot rate)");
        mcasp_chk_arm(s, false);
        return;
    case A_RTDM:
        st(&s->rtdm, v, be, 0xffffffff);
        return;
    case A_RINTCTL:
        st(&s->rintctl, v, be, 0xbf);
        mcasp_update_irq(s);
        return;
    case A_RSTAT:
        s->rstat &= ~(v & be & STAT_W1C);
        if (v & be & STAT_CKFAIL) {
            mcasp_chk_arm(s, false);
        }
        mcasp_update_irq(s);
        return;
    case A_RCLKCHK:
        st(&s->rclkchk, v, be, 0x00ffff0f);
        mcasp_chk_arm(s, false);
        return;
    case A_PIDTCTL:
        st(&s->pidtctl, v, be, 0x1);
        return;
    case A_XMASK:
        st(&s->xmask, v, be, 0xffffffff);
        return;
    case A_XFMT:
        st(&s->xfmt, v, be, 0x3ffff);
        mcasp_unimp(s, "XFMT", v, "XDATDLY (bit delay)");
        return;
    case A_AFSXCTL:
        st(&s->afsxctl, v, be, 0xff93);
        mcasp_unimp(s, "AFSXCTL", v, "frame sync width, polarity and pin");
        mcasp_update_clocks(s);
        return;
    case A_ACLKXCTL:
        st(&s->aclkxctl, v, be, 0xfffcffff);
        mcasp_unimp(s, "ACLKXCTL", v, "clock polarity, pin and adjust "
                    "(the divider sets the slot rate)");
        mcasp_update_clocks(s);
        return;
    case A_AHCLKXCTL:
        st(&s->ahclkxctl, v, be, 0xfffccfff);
        mcasp_unimp(s, "AHCLKXCTL", v, "clock polarity, pin and adjust "
                    "(the divider sets the slot rate)");
        mcasp_chk_arm(s, true);
        return;
    case A_XTDM:
        st(&s->xtdm, v, be, 0xffffffff);
        return;
    case A_XINTCTL:
        st(&s->xintctl, v, be, 0xbf);
        mcasp_update_irq(s);
        return;
    case A_XSTAT:
        s->xstat &= ~(v & be & STAT_W1C);
        if (v & be & STAT_CKFAIL) {
            mcasp_chk_arm(s, true);
        }
        mcasp_update_irq(s);
        return;
    case A_XCLKCHK:
        st(&s->xclkchk, v, be, 0x00ffff0f);
        mcasp_chk_arm(s, true);
        return;
    case A_XEVTCTL:
        st(&s->xevtctl, v, be, 0x1);
        return;
    case A_WFIFOCTL:
        w = s->wfifoctl;
        st(&w, v, be, FIFOCTL_RW);
        mcasp_set_wfifoctl(s, w);
        mcasp_update_irq(s);
        return;
    case A_RFIFOCTL:
        w = s->rfifoctl;
        st(&w, v, be, FIFOCTL_RW);
        mcasp_set_rfifoctl(s, w);
        return;
    }
    if (off >= A_DIT && off < A_DIT + 4 * TI_MCASP_DIT_WORDS) {
        st(&s->dit[(off - A_DIT) / 4], v, be, 0xffffffff);
        mcasp_unimp(s, "DIT channel status / user data", v, "DIT");
        return;
    }
    if (off >= A_SRCTL && off < A_SRCTL + 4 * TI_MCASP_NUM_SER) {
        uint32_t *r = &s->srctl[(off - A_SRCTL) / 4];

        st(r, v, be, SRCTL_RW);
        /*
         * XRDY clears on XSRCLR to 0, on a write to the serializer's
         * transmit buffer, or on SRMOD set to receive (2h) or
         * inactive (0) (sheet SRCTL0 XRDY)
         */
        if ((*r & SRCTL_SRMOD) == SRMOD_INACTIVE ||
            (*r & SRCTL_SRMOD) == SRMOD_RX) {
            *r &= ~SRCTL_XRDY;
        }
        return;
    }
    if (off >= A_XBUF && off < A_XBUF + 4 * TI_MCASP_NUM_SER) {
        unsigned n = (off - A_XBUF) / 4;

        if (!(s->xfmt & FMT_BUSEL)) {
            /* sheet XFMT XBUSEL 0: CFG writes "ignored with no effect" */
            qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: XBUF%u write "
                          "0x%08x ignored: XFMT XBUSEL 0 (the DATA port "
                          "writes)\n", s->id, n, v);
            return;
        }
        st(&s->xrbuf[n], v, be, 0xffffffff);
        if (s->srctl[n] & SRCTL_XRDY) {
            s->srctl[n] &= ~SRCTL_XRDY;
            /* XDATA falls once every ready serializer is written */
            if (!mcasp_any_xrdy(s)) {
                s->xstat &= ~STAT_DATA;
                mcasp_update_irq(s);
            }
        }
        return;
    }
    if (off >= A_RBUF && off < A_RBUF + 4 * TI_MCASP_NUM_SER) {
        st(&s->xrbuf[(off - A_RBUF) / 4], v, be, 0xffffffff);
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-mcasp: mcasp%u: write 0x%08x to "
                  "reserved offset 0x%" HWADDR_PRIx "\n", s->id, v, off);
}

static uint64_t mcasp_read(void *opaque, hwaddr addr, unsigned size)
{
    TIMcaspState *s = opaque;
    unsigned sh = (addr & 3) * 8;
    uint32_t w = mcasp_read_word(s, addr & ~3ULL);

    return extract32(w, sh, size * 8);
}

static void mcasp_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    TIMcaspState *s = opaque;
    unsigned sh = (addr & 3) * 8;
    uint32_t be = (size == 4 ? 0xffffffffu : ((1u << (size * 8)) - 1)) << sh;

    mcasp_write_word(s, addr & ~3ULL, (uint32_t)val << sh, be);
}

static const MemoryRegionOps mcasp_ops = {
    .read = mcasp_read,
    .write = mcasp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
    .valid.unaligned = false,
};

static void mcasp_reset_hold(Object *obj, ResetType type)
{
    TIMcaspState *s = TI_MCASP(obj);

    s->pwridlesysconfig = 0x2;
    s->pfunc = s->pdir = s->pdout = 0;
    s->gblctl = 0;
    s->amute = s->dlbctl = s->ditctl = 0;
    s->rmask = s->rfmt = s->afsrctl = s->rtdm = s->rintctl = 0;
    s->aclkrctl = 0x20;
    s->ahclkrctl = 0x8000;
    s->rstat = s->rclkchk = s->pidtctl = 0;
    s->xmask = s->xfmt = s->afsxctl = s->xtdm = s->xintctl = 0;
    s->aclkxctl = 0x60;
    s->ahclkxctl = 0x8000;
    s->xstat = s->xclkchk = s->xevtctl = 0;
    memset(s->dit, 0, sizeof(s->dit));
    memset(s->srctl, 0, sizeof(s->srctl));
    memset(s->xrbuf, 0, sizeof(s->xrbuf));
    s->wfifoctl = s->rfifoctl = FIFOCTL_RESET;
    s->xpos = s->rpos = -1;
    memset(s->xrsr, 0, sizeof(s->xrsr));
    s->wlvl = s->whead = s->rlvl = s->rhead = 0;
    s->wev_left = s->rev_left = 0;
    s->xmreq = s->rmreq = false;
    timer_del(s->xtimer);
    timer_del(s->rtimer);
    timer_del(s->xchk);
    timer_del(s->rchk);
    s->xcnt = s->rcnt = 0;
    /* the request is an input: kept; acknowledged again as IDLEMODE says */
    s->cs_ack = false;
    qemu_set_irq(s->clkstop_ack, 0);
}

static void mcasp_reset_exit(Object *obj, ResetType type)
{
    TIMcaspState *s = TI_MCASP(obj);

    mcasp_update_irq(s);
    /* every pin is an input again: release the lines that were driven */
    for (int n = 0; n < TI_MCASP_NUM_PINS; n++) {
        if (s->pin_level & (1u << n)) {
            qemu_set_irq(s->pin_out[n], 0);
        }
    }
    s->pin_level = 0;
}

/* PSC0 LPSC 3's clock stop request, a level */
static void mcasp_clkstop_req_in(void *opaque, int n, int level)
{
    TIMcaspState *s = opaque;

    s->cs_req = level;
    if (!level && s->cs_ack) {
        s->cs_ack = false;
        qemu_set_irq(s->clkstop_ack, 0);
    }
    mcasp_idle_eval(s);
}

static void mcasp_realize(DeviceState *dev, Error **errp)
{
    TIMcaspState *s = TI_MCASP(dev);

    memory_region_init_io(&s->iomem, OBJECT(s), &mcasp_ops, s,
                          TYPE_TI_MCASP, TI_MCASP_CFG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
    memory_region_init_io(&s->dat, OBJECT(s), &mcasp_dat_ops, s,
                          TYPE_TI_MCASP "-dat", TI_MCASP_DAT_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->dat);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq_tx);
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq_rx);
    qdev_init_gpio_out_named(dev, &s->dma_tx, "dma-tx", 1);
    qdev_init_gpio_out_named(dev, &s->dma_rx, "dma-rx", 1);
    s->xtimer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcasp_xtick, s);
    s->rtimer = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcasp_rtick, s);
    s->xchk = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcasp_xchk, s);
    s->rchk = timer_new_ns(QEMU_CLOCK_VIRTUAL, mcasp_rchk, s);
    qdev_init_gpio_out_named(dev, s->pin_out, "pin-out", TI_MCASP_NUM_PINS);
    qdev_init_gpio_in_named(dev, mcasp_pin_in, "pin-in", TI_MCASP_NUM_PINS);
    qdev_init_gpio_in_named(dev, mcasp_clkstop_req_in, "clkstop-req", 1);
    qdev_init_gpio_out_named(dev, &s->clkstop_ack, "clkstop-ack", 1);
}

static int mcasp_post_load(void *opaque, int version_id)
{
    TIMcaspState *s = opaque;

    if (s->wlvl > TI_MCASP_AFIFO_WORDS || s->whead >= TI_MCASP_AFIFO_WORDS ||
        s->rlvl > TI_MCASP_AFIFO_WORDS || s->rhead >= TI_MCASP_AFIFO_WORDS ||
        s->xpos >= 32 || s->rpos >= 32) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription vmstate_ti_mcasp = {
    .name = TYPE_TI_MCASP,
    .version_id = 4,
    .minimum_version_id = 4,
    .post_load = mcasp_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pwridlesysconfig, TIMcaspState),
        VMSTATE_UINT32(pfunc, TIMcaspState),
        VMSTATE_UINT32(pdir, TIMcaspState),
        VMSTATE_UINT32(pdout, TIMcaspState),
        VMSTATE_UINT32(pin_in, TIMcaspState),
        VMSTATE_UINT32(pin_level, TIMcaspState),
        VMSTATE_UINT32(gblctl, TIMcaspState),
        VMSTATE_UINT32(amute, TIMcaspState),
        VMSTATE_UINT32(dlbctl, TIMcaspState),
        VMSTATE_UINT32(ditctl, TIMcaspState),
        VMSTATE_UINT32(rmask, TIMcaspState),
        VMSTATE_UINT32(rfmt, TIMcaspState),
        VMSTATE_UINT32(afsrctl, TIMcaspState),
        VMSTATE_UINT32(aclkrctl, TIMcaspState),
        VMSTATE_UINT32(ahclkrctl, TIMcaspState),
        VMSTATE_UINT32(rtdm, TIMcaspState),
        VMSTATE_UINT32(rintctl, TIMcaspState),
        VMSTATE_UINT32(rstat, TIMcaspState),
        VMSTATE_UINT32(rclkchk, TIMcaspState),
        VMSTATE_UINT32(pidtctl, TIMcaspState),
        VMSTATE_UINT32(xmask, TIMcaspState),
        VMSTATE_UINT32(xfmt, TIMcaspState),
        VMSTATE_UINT32(afsxctl, TIMcaspState),
        VMSTATE_UINT32(aclkxctl, TIMcaspState),
        VMSTATE_UINT32(ahclkxctl, TIMcaspState),
        VMSTATE_UINT32(xtdm, TIMcaspState),
        VMSTATE_UINT32(xintctl, TIMcaspState),
        VMSTATE_UINT32(xstat, TIMcaspState),
        VMSTATE_UINT32(xclkchk, TIMcaspState),
        VMSTATE_UINT32(xevtctl, TIMcaspState),
        VMSTATE_UINT32_ARRAY(dit, TIMcaspState, TI_MCASP_DIT_WORDS),
        VMSTATE_UINT32_ARRAY(srctl, TIMcaspState, TI_MCASP_NUM_SER),
        VMSTATE_UINT32_ARRAY(xrbuf, TIMcaspState, TI_MCASP_NUM_SER),
        VMSTATE_UINT32(wfifoctl, TIMcaspState),
        VMSTATE_UINT32(rfifoctl, TIMcaspState),
        VMSTATE_INT32(xpos, TIMcaspState),
        VMSTATE_INT32(rpos, TIMcaspState),
        VMSTATE_INT64(xnext, TIMcaspState),
        VMSTATE_INT64(rnext, TIMcaspState),
        VMSTATE_TIMER_PTR(xtimer, TIMcaspState),
        VMSTATE_TIMER_PTR(rtimer, TIMcaspState),
        VMSTATE_UINT32_ARRAY(xrsr, TIMcaspState, TI_MCASP_NUM_SER),
        VMSTATE_UINT32_ARRAY(wfifo, TIMcaspState, TI_MCASP_AFIFO_WORDS),
        VMSTATE_UINT32(wlvl, TIMcaspState),
        VMSTATE_UINT32(whead, TIMcaspState),
        VMSTATE_UINT32_ARRAY(rfifo, TIMcaspState, TI_MCASP_AFIFO_WORDS),
        VMSTATE_UINT32(rlvl, TIMcaspState),
        VMSTATE_UINT32(rhead, TIMcaspState),
        VMSTATE_UINT32(wev_left, TIMcaspState),
        VMSTATE_UINT32(rev_left, TIMcaspState),
        VMSTATE_BOOL(xmreq, TIMcaspState),
        VMSTATE_BOOL(rmreq, TIMcaspState),
        VMSTATE_UINT32(xcnt, TIMcaspState),
        VMSTATE_UINT32(rcnt, TIMcaspState),
        VMSTATE_TIMER_PTR(xchk, TIMcaspState),
        VMSTATE_TIMER_PTR(rchk, TIMcaspState),
        VMSTATE_BOOL(cs_req, TIMcaspState),
        VMSTATE_BOOL(cs_ack, TIMcaspState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property mcasp_properties[] = {
    DEFINE_PROP_UINT32("id", TIMcaspState, id, 0),
    /*
     * HW-VERIFY(audio): AUXCLK runs at 24.576 MHz (48 kHz x 512); TI: TRM 5.5.24.2 and the dtsi give the clock (TISCI device 265 clock 0, its parent by CTRL_MMR0 MCASP0_CLKSEL) but not a rate the McASP sees by default; check: on a board read TISCI GET_FREQ of device 265 clock 0 after Linux has probed the sound card
     */
    DEFINE_PROP_UINT32("auxclk-hz", TIMcaspState, auxclk_hz,
                       TI_MCASP_AUXCLK_HZ),
    DEFINE_PROP_UINT32("sysclk-hz", TIMcaspState, sysclk_hz, 250000000),
};

static void mcasp_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.hold = mcasp_reset_hold;
    rc->phases.exit = mcasp_reset_exit;
    dc->realize = mcasp_realize;
    dc->vmsd = &vmstate_ti_mcasp;
    dc->user_creatable = false;
    device_class_set_props(dc, mcasp_properties);
}

static const TypeInfo mcasp_types[] = {
    {
        .name = TYPE_TI_MCASP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIMcaspState),
        .class_init = mcasp_class_init,
    },
};

DEFINE_TYPES(mcasp_types)
