/*
 * TI K3 GPIO module ("ti,keystone-gpio" IP), as on the J784S4
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project, no code taken. QEMU has no model of this block
 * (hw/gpio/omap_gpio.c is the OMAP1 GPIO, another register map).
 *
 * - Registers and reset values: TI's J784S4 register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheet 126 (GPIO0, GPIO2,
 *   GPIO4, GPIO6, WKUP_GPIO0, WKUP_GPIO1, one layout): 0x00 PID
 *   0x44832905, 0x04 PCR 0x1 (FREE), 0x08 BINTEN (bits 15:0, per-bank
 *   interrupt enable), then five register sets k = 0..4 at 0x10 + 0x28 k
 *   for banks 2k and 2k + 1: +0x00 DIR (reset all 1s, 1 = input), +0x04
 *   OUT_DATA, +0x08 SET_DATA (W1TS), +0x0c CLR_DATA (W1TC), both reading
 *   OUT_DATA, +0x10 IN_DATA (R, reset 0), +0x14/+0x18 SET/CLR_RIS_TRIG
 *   and +0x1c/+0x20 SET/CLR_FAL_TRIG (W1TS/W1TC, reading the trigger
 *   enables), +0x24 INTSTAT (W1TC). Set 4 is bank 8 only (bits 31:16
 *   reserved); its INTSTAT at 0xd4 is the last register.
 * - Behaviour: TRM SPRUJ52E §12.1.2 "GPIO": writes to SET/CLR/OUT do not
 *   change an input pin, IN_DATA returns the pin state (§12.1.2.3.2);
 *   rising, falling or both edges set INTSTAT whatever the direction, so
 *   an output toggled by software also triggers; the per-pin interrupts
 *   of each 16-pin bank are ORed into a bank interrupt gated by BINTEN
 *   (§12.1.2.3.3); INTSTAT bits clear on writing 1 (§12.1.2.3.3.3). Pins
 *   wired: §5.5.16.3, GPIOn_[66:143] and WKUP_GPIOn_[89:143] reserved.
 * - What the software does: TI's ti-linux-kernel 11.02.18
 *   drivers/gpio/gpio-davinci.c, read as a reference: set offsets 0x10,
 *   0x38, 0x60, 0x88, 0xb0; direction by SET/CLR_DATA then a
 *   read-modify-write of DIR; get from IN_DATA; edge triggers only
 *   (SET/CLR_RIS/FAL_TRIG), BINTEN = (1 << nirq) - 1; the chained bank
 *   handler reads INTSTAT, writes the bits back and loops until it reads
 *   0.
 *
 * - Bank interrupt: TRM Table 12-7 lists GPIO_GPIO_BANK_n as "Pulse".
 *   Each event that sets a new INTSTAT bit of bank b while BINTEN[b] is
 *   set sends one pulse (qemu_irq_pulse: the router forwards the rise and
 *   the fall, the GIC latches the rise of an edge SPI, as Linux sets them
 *   up: ti,intr-trigger-type = <1>). So a driver that clears only the bit
 *   it services, or leaves bits pending, still sees every later event.
 * - Per-pin interrupts GPINTj (Table 12-7 GPIO_0_INT[0:127], "Pulse";
 *   §12.1.2.3.3): one pulse on pin j's named out-line "pin-irq" for each
 *   occurrence of its enabled edge, whatever INTSTAT holds (the Note of
 *   §12.1.2.3.3.3: "it is not necessary to clear the status bits" for
 *   them), gated by its bank's BINTEN bit (§12.1.2.3.3.2: "the
 *   associated bank interrupt enable register bit in GPIO_BINTEN must also
 *   be set"). The same pulse is the pin's DMA event (Figure 12-5 note B).
 * - Wake event (TRM §5.5.16.3, GPIO as a wakeup source: the event is
 *   latched in the GPIO INSTAT register and gpio_lvl_intr goes to the SMS
 *   as a wakeup event; the appendix's
 *   WKUP_GPIOn_GPIO_LVL_OUT_0 to WKUP_TIFS0/HSM0 NVIC 204/205): the named
 *   out-line "lvl-irq", a level, high while any INTSTAT bit is set
 *   (inferred: the TRM names no gate).
 * - Register bits of pins without a pad (TRM §5.5.16.3: GPIOn_[66:143],
 *   WKUP_GPIOn_[89:143] reserved): stored as the register spreadsheet
 *   gives every bank (R/W, W1TS, W1TC; DIR8/OUT_DATA8/... bits 31:16 are
 *   its reserved R bits, DIR8's reading FFFFh); they have no pad, so their
 *   IN_DATA bit reads 0 and they never latch an edge (inferred).
 * - Shared pads (TRM §5.5.16.3, GPIO virtualization: every GPIO module of
 *   a domain reaches the same pins, and the pad's PADCONFIG VGPIO_SEL
 *   field picks which module drives it; set up
 *   by the SoC with ti_k3_gpio_share_pads()): one external level per pad,
 *   driven onto any member's in-line or pin<N> property; the pad is
 *   driven by the member VGPIO_SEL selects (its DIR and OUT), and every
 *   member reads the pad in IN_DATA and latches its edges with its own
 *   triggers (inferred: the TRM says which module controls the pin, not
 *   that the others are cut off from its input; the per-pin interrupts
 *   are selected by the SoC, the bank interrupts are not multiplexed).
 *   So an output of an unselected member reaches no pad. Board devices
 *   stay wired to the first member's lines, which carry the pad level.
 * - Debounce (TRM 5.1.2.15, Table 5-10; the pad logic, set up by the SoC
 *   through ti_k3_gpio_set_debounce_fn() from PADCONFIGn DEBOUNCE_SEL and
 *   WKUP_CTRL_MMR0 DBOUNCE_CFG1-6): a level driven from outside reaches
 *   the pad only after it has held for the period; a change back before
 *   then is filtered out (virtual time; pending changes migrate).
 *
 * Choices where the sources are silent (inferred):
 * - INTSTAT latches an edge whatever BINTEN says; BINTEN gates only the
 *   bank and per-pin pulses. An edge on a pin whose INTSTAT bit is still
 *   set is no new event for the bank (no bank pulse; the per-pin pulse
 *   still goes). A BINTEN write that enables a bank with INTSTAT bits
 *   pending sends one bank pulse (the event is not lost by enabling
 *   late); clearing INTSTAT or disabling sends nothing.
 * - The first write that sets a register bit of a pin without a pad (a 1
 *   to SET_DATA, SET_RIS/FAL_TRIG or OUT_DATA, a 0 to DIR) is logged as a
 *   guest error, once per reset: the bit is stored but reaches no pad. 1s
 *   to CLR_* and INTSTAT are not logged (TI's probe writes CLR_*_TRIG =
 *   ~0).
 * - IN_DATA of an output pin reads the level driven (OUT_DATA); an input
 *   nobody drives reads 0 (the spreadsheet's IN_DATA reset), unless the
 *   pull-up-lo/-hi properties say the board pulls it high or its pad's
 *   pull-up is on.
 * - The pad's driver and pulls (register sheet 76 PADCONFIGn: TX_DIS
 *   "1 - Driver is disabled", PULLUDEN "active low ... 0 - Pullup /
 *   Pulldown enabled", PULLTYPESEL "0 - Pulldown selected 1 - Pullup
 *   selected"; given by the SoC through pad_ctl()'s flags): with TX_DIS
 *   the selected instance's output does not reach the pad; a pad nothing
 *   has driven from outside (no in-line or pin<N> write yet) reads 1
 *   with a pull-up, 0 with a pull-down or no pull. A level once driven
 *   from outside stays (QEMU lines have no high-impedance state), and a
 *   board pull-up (the properties) wins over the pad's pull-down.
 * - Device reset leaves the levels driven from outside alone (they are
 *   the board's state, not the module's).
 * - Pinmux (TRM 12.1.2.2 Table 12-8 note 2: "Only GPIOs enabled through
 *   ... PADCONFIG ... registers for a particular instance can operate on
 *   I/O pins"; pad_ctl()'s flag TI_K3_GPIO_PADF_NOT_GPIO): no instance
 *   drives a pad muxed to another function, and the GPIO input of such a
 *   pin reads 0 (IN_DATA, the edge detectors); the pad itself (out-lines,
 *   pin<N>) keeps the level driven from outside.
 * - Clock stop (TRM 5.5.16.3; ti_k3_gpio_set_clk_fn()): while the SoC
 *   says the module's clock stop request is in force no register access
 *   reaches the module (TI's "null endpoint": a read gives 0, a write is
 *   dropped, both logged as guest errors); with the clock really stopped
 *   no edge is latched either, while a module kept clocked for wake-up
 *   still latches its enabled edges in INTSTAT and drives "lvl-irq".
 *
 * Readings to check on a real board (one line each, collected by the
 * project's tools/hw-verify-list.py into docs/hw-verify.md):
 * HW-VERIFY(gpio): INTSTAT latches an enabled edge whatever BINTEN says, and BINTEN gates only the bank and per-pin pulses; TI: TRM 12.1.2.3.3 says the bank enable gates the interrupt to the host, silent on INTSTAT with the bank disabled; check: BINTEN 0, enable an edge and toggle the pin, read INTSTAT
 * HW-VERIFY(gpio): an edge on a pin whose INTSTAT bit is still set sends no new bank pulse, and enabling a bank in BINTEN with INTSTAT bits pending sends one pulse; TI: Table 12-7 calls GPIO_GPIO_BANK_n a pulse, silent on when it repeats; check: count the GIC edge interrupts for two edges without clearing INTSTAT, and for a late BINTEN write
 * HW-VERIFY(gpio): the wake event gpio_lvl_intr is a level, high while any INTSTAT bit is set, with no enable of its own; TI: TRM 5.5.16.3 says the latched INTSTAT event is sent to the SMS, silent on its gating; check: in deep sleep with one edge enabled, see whether a pin with BINTEN 0 wakes the DM
 * HW-VERIFY(gpio): the register bits of GPIOs without a ball (MAIN 66-143, WKUP 89-143) are stored and read back as the workbook's R/W, and their IN_DATA bit reads 0; TI: sheet 125 gives R/W for all 144 GPIOs, TRM 5.5.16.3 calls GPIOn_[66:143] and WKUP_GPIOu_[89:143] reserved (the two disagree); check: write DIR45 = 0 on GPIO0 and read it back, read IN_DATA45
 * HW-VERIFY(gpio): with shared pads every instance of the domain reads the pad in IN_DATA and latches its edges, only the instance VGPIO_SEL selects drives it; TI: TRM 5.5.16.3 says VGPIO_SEL lets any module control the pin, silent on what the unselected modules read; check: drive a ball, read IN_DATA of GPIO0 and GPIO2 with VGPIO_SEL 0
 * HW-VERIFY(gpio): the GPIO input of a pin whose pad is muxed to another function reads 0, so IN_DATA shows 0 and a change of MUXMODE to or from 7 with the pad high is a rising or falling edge for the triggers; TI: TRM 12.1.2.2 Table 12-8 note 2 says only GPIOs enabled through PADCONFIG can operate on I/O pins, silent on the level the module's input then sees; check: U-Boot on the EVM, a free ball held high (GPIO0_17, PADCONFIG17 0x0011c044 after the partition 7 kick): `mw.l 0x0011c044 0x00050000` (mux mode 0, receiver on) and `md.l 0x00600020 1` (IN_DATA01): the model is right if bit 17 reads 0
 * HW-VERIFY(gpio): a register access the clock stop keeps from the module reads 0 and a write is dropped, without a bus error; with the clock stopped (WAKEN 0) an edge on a pin is not latched, also not when the clock comes back; TI: TRM 5.5.16.3 says accesses are routed to a null endpoint and that a module without its clock cannot detect transitions, silent on the read value, on an error response and on a level that changed while stopped; check: U-Boot on the EVM: WKUP_GPIO_CTRL 0x43004020 = 1 (after the partition 1 kick), WKUP_PSC0 LPSC 3 to Disable (MDCTL3 0x42000a0c = 2, PTCMD 0x42000120 = 1), `md.l 0x42110000 1` (PID): the model expects 0 and no abort
 * HW-VERIFY(gpio): a pad nothing drives reads 0 with its pull off, and a board pull-up wins over the pad's pull-down; TI: sheet 76 gives PULLUDEN and PULLTYPESEL, silent on a floating input (the data sheet gives the pull currents); check: read IN_DATA of an unconnected ball with PULLUDEN 1, and of a ball with a board pull-up and the pad's pull-down on
 *
 * Interfaces
 * ----------
 * - MMIO region 0x100 (the dtb's reg size); 32-bit accesses only.
 * - 144 unnamed GPIO in-lines: the level driven onto pin N from outside.
 * - 144 unnamed GPIO out-lines: the pad level of pin N (an output's
 *   OUT bit, an input's driven level); sent only on a change. The named
 *   out-lines "pad" (144) carry the same levels, for the SoC's pad logic
 *   (the PADCONFIG wake-up latch), so board wiring keeps the unnamed ones.
 * - Named GPIO out "bank-irq", num-bank-irqs lines: the bank interrupts
 *   (into the GPIOMUX routers on the J784S4); "pin-irq" (144): the
 *   per-pin pulses; "lvl-irq" (1): the wake event level.
 * - QOM bool property pin<N> per wired pin, for software in the loop over
 *   QMP: qom-get reads the pad level, qom-set drives the pin from
 *   outside (as the in-line does; on a pin a board device drives too,
 *   the last writer wins: QEMU has no wired-AND).
 * - Properties pull-up-lo (pins 0-63) and pull-up-hi (pins 64-127),
 *   uint64 masks, default 0: the external level of those pins at
 *   realize, i.e. a board pull-up until something drives the pin.
 *   Bits of unwired pins are an error; pins 128-143 can't be pulled
 *   (no instance on the J784S4 has more than 89 pins).
 * - Limits: an output change reaches only the out-lines (QEMU devices),
 *   no QMP event; poll pin<N> with qom-get. The out-lines are sent on a
 *   change of the pad level only, also at reset exit: a consumer that
 *   resets its own view is not told the level again.
 *
 * Not modelled
 * ------------
 * - No pinmux (MUXMODE: a pad is a GPIO pad whatever it says), no
 *   output-only WKUP_GPO buffers.
 * - Firewalls, the module's power and clock (the registers stay
 *   accessible when TISCI turns the device off; edges are seen at once,
 *   with no VBUS_CLK synchroniser; the J784S4's WKUP_GPIO wake clock
 *   WKUP_GPIO_CLKSEL is the SoC's, through the debounce function: a
 *   transition holds 2 of its periods before it lands). The
 *   emulation suspend bits PCR SOFT/FREE are read-only (FREE 1: "GPIO
 *   runs free in emulation suspend", §12.1.2.3.4), so there is nothing
 *   to model.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/gpio/ti-k3-gpio.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qemu/timer.h"
#include "trace.h"

#define TI_K3_GPIO_PID          0x44832905
#define TI_K3_GPIO_PCR          0x1

#define R_PID                   0x00
#define R_PCR                   0x04
#define R_BINTEN                0x08
#define R_SET0                  0x10
#define SET_STRIDE              0x28
#define R_LAST                  0xd4    /* INTSTAT8 */

/* offsets within a register set */
#define S_DIR                   0x00
#define S_OUT_DATA              0x04
#define S_SET_DATA              0x08
#define S_CLR_DATA              0x0c
#define S_IN_DATA               0x10
#define S_SET_RIS_TRIG          0x14
#define S_CLR_RIS_TRIG          0x18
#define S_SET_FAL_TRIG          0x1c
#define S_CLR_FAL_TRIG          0x20
#define S_INTSTAT               0x24

/* Register bits of set @k: set 4 is bank 8 only (bits 31:16 reserved). */
static uint32_t ti_k3_gpio_regmask(int k)
{
    return k == TI_K3_GPIO_NUM_SETS - 1 ? 0xffff : UINT32_MAX;
}

/* Bits of set @k that belong to wired pins (pins with a pad). */
static uint32_t ti_k3_gpio_pinmask(TIK3GpioState *s, int k)
{
    int first = 32 * k;

    if (s->num_pins <= first) {
        return 0;
    }
    if (s->num_pins >= first + 32) {
        return UINT32_MAX;
    }
    return MAKE_64BIT_MASK(0, s->num_pins - first);
}

/* Which instance drives pin @n's pad (pad_ctl), as an index or PAD_*. */
static int ti_k3_gpio_ctl(TIK3GpioState *s, int n, unsigned *flags)
{
    unsigned fl = 0;
    int c;

    if (flags) {
        *flags = 0;
    }
    if (!s->pad_ctl) {
        return TI_K3_GPIO_PAD_OWN;
    }
    c = s->pad_ctl(s->pad_ctl_opaque, s, n, &fl);
    if (flags) {
        *flags = fl;
    }
    return c >= s->grp_n ? TI_K3_GPIO_PAD_NONE : c;
}

/*
 * The pad levels of set @k: the external level where the instance that
 * drives the pad has the pin as an input (DIR 1), no instance drives it
 * or the pad's driver is off (TX_DIS), else that instance's OUT bit.
 * A pad that drives a level of its own (TI_K3_GPIO_PADF_DRIVE) has it.
 * A pad nothing drives, from outside or inside, reads its pull: 1 with a
 * board pull-up (pull-up-lo/-hi) or the pad's pull-up, else 0. With
 * shared pads (VGPIO_SEL) every member reads the same pad. *@cut takes
 * the pins whose pad is muxed to another function (no GPIO input).
 */
static uint32_t ti_k3_gpio_pads(TIK3GpioState *s, int k, uint32_t *cut)
{
    uint32_t mask = ti_k3_gpio_pinmask(s, k);
    uint32_t lvl = 0;

    *cut = 0;
    if (!s->pad_ctl) {
        return ((s->dir[k] & s->ext[k]) | (~s->dir[k] & s->out[k])) & mask;
    }
    for (int i = 0; i < 32; i++) {
        unsigned fl;
        int c;
        TIK3GpioState *o;

        if (!(mask & BIT(i))) {
            continue;
        }
        c = ti_k3_gpio_ctl(s, 32 * k + i, &fl);
        o = c == TI_K3_GPIO_PAD_OWN ? s : c >= 0 ? s->grp[c] : NULL;
        if (fl & TI_K3_GPIO_PADF_NOT_GPIO) {
            /* muxed to another function: no GPIO drives or reads it */
            *cut |= BIT(i);
            o = NULL;
        }
        if (fl & TI_K3_GPIO_PADF_DRIVE) {
            /* the pad's own level (deep sleep): it wins over all else */
            lvl |= fl & TI_K3_GPIO_PADF_DRIVE_HI ? BIT(i) : 0;
            continue;
        }
        if (!o || (o->dir[k] & BIT(i)) || (fl & TI_K3_GPIO_PADF_TX_DIS)) {
            lvl |= s->ext[k] & BIT(i);
            if ((fl & TI_K3_GPIO_PADF_PULL_UP) && !(s->drv[k] & BIT(i))) {
                lvl |= BIT(i);
            }
        } else {
            lvl |= o->out[k] & BIT(i);
        }
    }
    return lvl;
}

/* The banks with an INTSTAT bit in @bits (one bit per pin of set @k). */
static uint32_t ti_k3_gpio_banks_of(int k, uint32_t bits)
{
    return ((bits & 0xffff) ? BIT(2 * k) : 0) |
           ((bits >> 16) ? BIT(2 * k + 1) : 0);
}

/*
 * One pulse on each bank interrupt in @banks that BINTEN enables: the
 * router forwards both changes and the GIC latches the rising one.
 */
static void ti_k3_gpio_pulse_banks(TIK3GpioState *s, uint32_t banks)
{
    banks &= s->binten & MAKE_64BIT_MASK(0, s->num_bank_irqs);
    for (int b = 0; b < s->num_bank_irqs; b++) {
        if (banks & BIT(b)) {
            trace_ti_k3_gpio_irq(s->tisci_dev_id, b);
            qemu_irq_pulse(s->bank_irq[b]);
        }
    }
}

/*
 * One pulse on the per-pin interrupt of each pin of set @k in @edges
 * whose bank BINTEN enables (GPINTj, TRM Table 12-7, §12.1.2.3.3.2).
 */
static void ti_k3_gpio_pulse_pins(TIK3GpioState *s, int k, uint32_t edges)
{
    uint32_t on = 0;

    if (s->binten & BIT(2 * k)) {
        on |= 0xffff;
    }
    if (s->binten & BIT(2 * k + 1)) {
        on |= 0xffff0000;
    }
    edges &= on;
    for (int i = 0; edges && i < 32; i++) {
        if (edges & BIT(i)) {
            edges &= ~BIT(i);
            trace_ti_k3_gpio_pin_irq(s->tisci_dev_id, 32 * k + i);
            qemu_irq_pulse(s->pin_irq[32 * k + i]);
        }
    }
}

/* The wake event level (gpio_lvl_intr): any INTSTAT bit set. */
static void ti_k3_gpio_update_lvl(TIK3GpioState *s)
{
    bool lvl = false;

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        lvl |= s->intstat[k] != 0;
    }
    if (lvl != s->lvl) {
        s->lvl = lvl;
        trace_ti_k3_gpio_lvl(s->tisci_dev_id, lvl);
        qemu_set_irq(s->lvl_irq, lvl);
    }
}

/* The state of the module's clock (TI_K3_GPIO_CLK_*), from the SoC. */
static int ti_k3_gpio_clk(TIK3GpioState *s)
{
    return s->clk ? s->clk(s->clk_opaque, s) : TI_K3_GPIO_CLK_ON;
}

/* An access while the clock stop request is in force: not the module's. */
static bool ti_k3_gpio_no_access(TIK3GpioState *s, hwaddr offset,
                                 const char *what)
{
    if (ti_k3_gpio_clk(s) == TI_K3_GPIO_CLK_ON) {
        return false;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-gpio: dev %u: %s of offset 0x%02"
                  HWADDR_PRIx " while its clock stop is in force: not "
                  "routed to the module (TRM 5.5.16.3)\n",
                  s->tisci_dev_id, what, offset);
    return true;
}

/*
 * Recompute the pad levels after any change of DIR, OUT or an external
 * level: an edge on a pin whose trigger is enabled latches its INTSTAT
 * bit, a changed pad level goes out on its out-line.
 */
static void ti_k3_gpio_update(TIK3GpioState *s)
{
    uint32_t banks = 0;
    bool stopped = ti_k3_gpio_clk(s) == TI_K3_GPIO_CLK_STOPPED;

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        uint32_t cut;
        uint32_t level = ti_k3_gpio_pads(s, k, &cut);
        uint32_t diff = level ^ s->level[k];
        /* the module's input: 0 where the pad is not muxed to GPIO */
        uint32_t in = level & ~cut;
        uint32_t idiff = in ^ (s->level[k] & ~s->cut[k]);
        uint32_t edges;

        s->cut[k] = cut;
        if (!diff && !idiff) {
            continue;
        }
        /* a module without its clock detects no transition (5.5.16.3) */
        edges = stopped ? 0 :
                (idiff & in & s->ris[k]) | (idiff & ~in & s->fal[k]);
        /* HW-VERIFY(gpio): the bank interrupt pulses once for each event that sets a new GPIO_INTSTAT bit: a second enabled edge on a pin whose INTSTAT bit is still set gives no pulse, an edge on another pin of the same bank does; TI: TRM SPRUJ52E Table 12-7 lists GPIO_GPIO_BANK_n as Pulse and 12.1.2.3.3 ORs the pins of a bank; silent on a repeated edge with the status bit still set; check: Linux on the EVM with `gpiomon -e rising` held on GPIO0_17 so that the bank is routed (GPIOMUX_INTRTR0: the output j whose MUXCNTL_j at 0x00A00004 + 4 x j reads MUX_CNTL 146, GIC INTID 384 + j), then halt the A72 cores with JTAG: make a rising edge on the pin (jumper), see the INTID pending in GICD_ISPENDR (0x01800200 + 4 x (INTID / 32)), clear it through GICD_ICPENDR (0x01800280 + 4 x (INTID / 32)) leaving INTSTAT01 0x00600034 bit 17 set, pin low and high again: the model is right if the INTID is not pending again, and pending again after an edge on another enabled pin of bank 1 */
        banks |= ti_k3_gpio_banks_of(k, edges & ~s->intstat[k]);
        /* HW-VERIFY(gpio): GPIO_INTSTAT latches an enabled edge whether or not GPIO_BINTEN enables the pin's bank; BINTEN gates only the bank interrupt; TI: silent (TRM SPRUJ52E 12.1.2.3.3 has BINTEN enable the bank interrupt and RIS_TRIG/FAL_TRIG set INTSTAT; it does not say whether INTSTAT still latches with the bank disabled); check: U-Boot prompt, GPIO0_17 (GPIO0 at 0x00600000, bit 17 of the 01 register set, bank 1; if the board uses that pin take another free one and its pad register): pad to GPIO with the receiver on, `mw.l 0x0011d008 0x68ef3490`, `mw.l 0x0011d00c 0xd172bc5a`, `mw.l 0x0011c044 0x00050007`, then `mw.l 0x00600008 0` (BINTEN), `mw.l 0x00600034 0xffffffff` (clear INTSTAT01), `mw.l 0x00600024 0x00020000` (SET_RIS_TRIG01), `mw.l 0x0060001c 0x00020000` (CLR_DATA01), `mw.l 0x00600010 0xfffdffff` (DIR01, pin 17 output), `mw.l 0x00600018 0x00020000` (SET_DATA01), `md.l 0x00600034 1`: the model is right if bit 17 is set */
        s->intstat[k] |= edges;
        s->level[k] = level;
        for (int i = 0; i < 32; i++) {
            if (diff & BIT(i)) {
                trace_ti_k3_gpio_pin(s->tisci_dev_id, 32 * k + i,
                                     !!(level & BIT(i)));
                qemu_set_irq(s->pin_out[32 * k + i], !!(level & BIT(i)));
                qemu_set_irq(s->pad_out[32 * k + i], !!(level & BIT(i)));
            }
        }
        ti_k3_gpio_pulse_pins(s, k, edges);
    }
    ti_k3_gpio_pulse_banks(s, banks);
    ti_k3_gpio_update_lvl(s);
}

static void ti_k3_gpio_set_ext1(TIK3GpioState *s, int n, bool level)
{
    if (level) {
        s->ext[n / 32] |= BIT(n % 32);
    } else {
        s->ext[n / 32] &= ~BIT(n % 32);
    }
}

/* The external level of pin @n: of its pad, shared by the group. */
static void ti_k3_gpio_set_ext(TIK3GpioState *s, int n, bool level)
{
    if (ti_k3_gpio_ctl(s, n, NULL) == TI_K3_GPIO_PAD_OWN) {
        ti_k3_gpio_set_ext1(s, n, level);
        s->drv[n / 32] |= BIT(n % 32);
        return;
    }
    for (int m = 0; m < s->grp_n; m++) {
        ti_k3_gpio_set_ext1(s->grp[m], n, level);
        s->grp[m]->drv[n / 32] |= BIT(n % 32);
    }
}

/*
 * Recompute after a change of DIR, OUT or a pad's external level: every
 * member of a group reads the shared pads.
 */
static void ti_k3_gpio_update_all(TIK3GpioState *s)
{
    if (!s->grp_n) {
        ti_k3_gpio_update(s);
        return;
    }
    for (int m = 0; m < s->grp_n; m++) {
        ti_k3_gpio_update(s->grp[m]);
    }
}

void ti_k3_gpio_share_pads(TIK3GpioState **members, int n,
                           int (*ctl)(void *opaque, TIK3GpioState *s,
                                      int pin, unsigned *flags),
                           void *opaque)
{
    uint32_t ext[TI_K3_GPIO_NUM_SETS] = { 0 };

    assert(n > 0 && n <= TI_K3_GPIO_MAX_GROUP);
    for (int m = 0; m < n; m++) {
        TIK3GpioState *g = members[m];

        g->grp_n = n;
        memcpy(g->grp, members, n * sizeof(*members));
        g->pad_ctl = ctl;
        g->pad_ctl_opaque = opaque;
        for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
            ext[k] |= g->ext[k];
        }
    }
    /* a pull-up on any member's pin pulls the shared pad */
    for (int m = 0; m < n; m++) {
        for (int p = 0; p < members[m]->num_pins; p++) {
            if (ti_k3_gpio_ctl(members[m], p, NULL) != TI_K3_GPIO_PAD_OWN) {
                ti_k3_gpio_set_ext1(members[m], p,
                                    ext[p / 32] & BIT(p % 32));
            }
        }
    }
}

void ti_k3_gpio_pads_changed(TIK3GpioState *s)
{
    ti_k3_gpio_update_all(s);
}

void ti_k3_gpio_set_clk_fn(TIK3GpioState *s,
                           int (*fn)(void *opaque, TIK3GpioState *g),
                           void *opaque)
{
    s->clk = fn;
    s->clk_opaque = opaque;
}

/* Re-arm the debounce timer for the earliest pending change. */
static void ti_k3_gpio_db_arm(TIK3GpioState *s)
{
    int64_t next = INT64_MAX;

    for (int n = 0; n < TI_K3_GPIO_MAX_PINS; n++) {
        if (s->db_pend[n / 32] & BIT(n % 32)) {
            next = MIN(next, s->db_deadline[n]);
        }
    }
    if (next == INT64_MAX) {
        timer_del(s->db_timer);
    } else {
        timer_mod(s->db_timer, next);
    }
}

/* Debounce periods over: the pending levels reach the pads. */
static void ti_k3_gpio_db_expired(void *opaque)
{
    TIK3GpioState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int n = 0; n < TI_K3_GPIO_MAX_PINS; n++) {
        if ((s->db_pend[n / 32] & BIT(n % 32)) && s->db_deadline[n] <= now) {
            s->db_pend[n / 32] &= ~BIT(n % 32);
            ti_k3_gpio_set_ext(s, n, s->db_val[n / 32] & BIT(n % 32));
            trace_ti_k3_gpio_debounced(s->tisci_dev_id, n,
                                       !!(s->db_val[n / 32] & BIT(n % 32)));
        }
    }
    ti_k3_gpio_update_all(s);
    ti_k3_gpio_db_arm(s);
}

/*
 * The level driven onto pin @n from outside. With a debounce period
 * (ti_k3_gpio_set_debounce_fn(), the SoC's PADCONFIG DEBOUNCE_SEL) the
 * new level reaches the pad only once it has held that long; a change
 * back before then is filtered out.
 */
static void ti_k3_gpio_set_input(void *opaque, int n, int level)
{
    TIK3GpioState *s = opaque;
    int64_t d = s->debounce_ns ? s->debounce_ns(s->debounce_opaque, s, n) : 0;

    assert(n >= 0 && n < TI_K3_GPIO_MAX_PINS);
    if (d <= 0) {
        s->db_pend[n / 32] &= ~BIT(n % 32);
        ti_k3_gpio_set_ext(s, n, level);
        ti_k3_gpio_update_all(s);
        ti_k3_gpio_db_arm(s);
        return;
    }
    if (!!level == !!(s->ext[n / 32] & BIT(n % 32))) {
        s->db_pend[n / 32] &= ~BIT(n % 32);     /* a glitch, filtered */
    } else if (!(s->db_pend[n / 32] & BIT(n % 32)) ||
               !!level != !!(s->db_val[n / 32] & BIT(n % 32))) {
        s->db_pend[n / 32] |= BIT(n % 32);
        if (level) {
            s->db_val[n / 32] |= BIT(n % 32);
        } else {
            s->db_val[n / 32] &= ~BIT(n % 32);
        }
        s->db_deadline[n] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + d;
    }
    ti_k3_gpio_db_arm(s);
}

void ti_k3_gpio_set_debounce_fn(TIK3GpioState *s,
                                int64_t (*fn)(void *opaque, TIK3GpioState *g,
                                              int pin),
                                void *opaque)
{
    s->debounce_ns = fn;
    s->debounce_opaque = opaque;
}

/*
 * Log, once per reset, a write to set @k that sets a register bit of a
 * pin without a pad (the bit is stored, no pad follows it): a 1 to SET_DATA,
 * SET_RIS/FAL_TRIG or OUT_DATA, a 0 to DIR (an output). 1s written to
 * CLR_* or INTSTAT change nothing there and are not logged: TI's
 * gpio-davinci writes CLR_RIS/FAL_TRIG = ~0 at probe and INTSTAT = ~0.
 */
static void ti_k3_gpio_check_unwired(TIK3GpioState *s, int k, hwaddr r,
                                     hwaddr offset, uint32_t val)
{
    uint32_t unwired = ti_k3_gpio_regmask(k) & ~ti_k3_gpio_pinmask(s, k);
    uint32_t bits;

    switch (r) {
    case S_DIR:
        bits = ~val & unwired;
        break;
    case S_OUT_DATA:
    case S_SET_DATA:
    case S_SET_RIS_TRIG:
    case S_SET_FAL_TRIG:
        bits = val & unwired;
        break;
    default:
        return;
    }
    if (bits && !s->unpinned_logged) {
        s->unpinned_logged = true;
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: dev %u: write 0x%08x to 0x%02" HWADDR_PRIx
                      " sets bits 0x%08x of pins without a pad (above %u):"
                      " stored, no pad (logged once)\n", __func__,
                      s->tisci_dev_id, val, offset, bits, s->num_pins);
    }
}

static uint64_t ti_k3_gpio_read(void *opaque, hwaddr offset, unsigned size)
{
    TIK3GpioState *s = opaque;
    uint32_t val = 0;

    if (ti_k3_gpio_no_access(s, offset, "read")) {
        return 0;
    }
    switch (offset) {
    case R_PID:
        val = TI_K3_GPIO_PID;
        break;
    case R_PCR:
        val = TI_K3_GPIO_PCR;
        break;
    case R_BINTEN:
        val = s->binten;
        break;
    case R_SET0 ... R_LAST: {
        int k = (offset - R_SET0) / SET_STRIDE;

        switch ((offset - R_SET0) % SET_STRIDE) {
        case S_DIR:
            val = s->dir[k];
            break;
        case S_OUT_DATA:
        case S_SET_DATA:
        case S_CLR_DATA:
            val = s->out[k];
            break;
        case S_IN_DATA:
            val = s->level[k] & ~s->cut[k];
            break;
        case S_SET_RIS_TRIG:
        case S_CLR_RIS_TRIG:
            val = s->ris[k];
            break;
        case S_SET_FAL_TRIG:
        case S_CLR_FAL_TRIG:
            val = s->fal[k];
            break;
        case S_INTSTAT:
            val = s->intstat[k];
            break;
        }
        break;
    }
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: dev %u: read of reserved offset 0x%02" HWADDR_PRIx
                      "\n", __func__, s->tisci_dev_id, offset);
        break;
    }
    trace_ti_k3_gpio_read(s->tisci_dev_id, offset, val);
    return val;
}

static void ti_k3_gpio_write(void *opaque, hwaddr offset, uint64_t value,
                             unsigned size)
{
    TIK3GpioState *s = opaque;
    uint32_t val = value;

    trace_ti_k3_gpio_write(s->tisci_dev_id, offset, val);
    if (ti_k3_gpio_no_access(s, offset, "write")) {
        return;
    }
    switch (offset) {
    case R_BINTEN: {
        /* HW-VERIFY(gpio): a GPIO_BINTEN write that enables a bank while GPIO_INTSTAT bits of that bank are already set sends one bank interrupt pulse; clearing INTSTAT bits while others stay set, or disabling the bank, sends none; TI: silent (TRM SPRUJ52E 12.1.2.3.3.1 describes BINTEN as the bank enable only); check: Linux on the EVM with `gpiomon -e rising` running on GPIO0_17 (pad as an input): `devmem2 0x00600008 w 0` (BINTEN off), make a rising edge on the pin with a jumper (`devmem2 0x00600034 w` shows bit 17 set, gpiomon prints nothing), then `devmem2 0x00600008 w 0x1f`: the model is right if gpiomon now reports the one event */
        /* a bank enabled with bits pending gets one pulse */
        uint32_t on = val & 0xffff & ~s->binten;
        uint32_t pending = 0;

        for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
            pending |= ti_k3_gpio_banks_of(k, s->intstat[k]);
        }
        s->binten = val & 0xffff;
        ti_k3_gpio_pulse_banks(s, on & pending);
        return;
    }
    case R_SET0 ... R_LAST: {
        int k = (offset - R_SET0) / SET_STRIDE;
        hwaddr r = (offset - R_SET0) % SET_STRIDE;
        uint32_t mask = ti_k3_gpio_regmask(k);

        if (r == S_IN_DATA) {
            break;
        }
        ti_k3_gpio_check_unwired(s, k, r, offset, val & mask);
        val &= mask;
        switch (r) {
        case S_DIR:
            /* DIR8's reserved bits 31:16 read FFFFh (R) */
            s->dir[k] = val | ~mask;
            break;
        case S_OUT_DATA:
            s->out[k] = val;
            break;
        case S_SET_DATA:
            s->out[k] |= val;
            break;
        case S_CLR_DATA:
            s->out[k] &= ~val;
            break;
        case S_SET_RIS_TRIG:
            s->ris[k] |= val;
            break;
        case S_CLR_RIS_TRIG:
            s->ris[k] &= ~val;
            break;
        case S_SET_FAL_TRIG:
            s->fal[k] |= val;
            break;
        case S_CLR_FAL_TRIG:
            s->fal[k] &= ~val;
            break;
        case S_INTSTAT:
            s->intstat[k] &= ~val;
            break;
        }
        ti_k3_gpio_update_all(s);
        return;
    }
    default:
        break;
    }
    /* PID, PCR, IN_DATA (read-only) or a reserved offset */
    qemu_log_mask(LOG_GUEST_ERROR,
                  "%s: dev %u: write 0x%08x to %s offset 0x%02" HWADDR_PRIx
                  ", ignored\n", __func__, s->tisci_dev_id, val,
                  offset == R_PID || offset == R_PCR ||
                  (offset >= R_SET0 && offset <= R_LAST) ?
                  "read-only" : "reserved", offset);
}

static const MemoryRegionOps ti_k3_gpio_ops = {
    .read = ti_k3_gpio_read,
    .write = ti_k3_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static bool ti_k3_gpio_pin_index(TIK3GpioState *s, const char *name,
                                 unsigned *pin, Error **errp)
{
    if (sscanf(name, "pin%u", pin) != 1 || *pin >= s->num_pins) {
        error_setg(errp, "%s: no such pin", name);
        return false;
    }
    return true;
}

static void ti_k3_gpio_get_pin(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    TIK3GpioState *s = TI_K3_GPIO(obj);
    unsigned pin;
    bool level;

    if (!ti_k3_gpio_pin_index(s, name, &pin, errp)) {
        return;
    }
    level = s->level[pin / 32] & BIT(pin % 32);
    visit_type_bool(v, name, &level, errp);
}

static void ti_k3_gpio_set_pin(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    TIK3GpioState *s = TI_K3_GPIO(obj);
    unsigned pin;
    bool level;

    if (!ti_k3_gpio_pin_index(s, name, &pin, errp) ||
        !visit_type_bool(v, name, &level, errp)) {
        return;
    }
    ti_k3_gpio_set_input(s, pin, level);
}

static void ti_k3_gpio_reset_hold(Object *obj, ResetType type)
{
    TIK3GpioState *s = TI_K3_GPIO(obj);

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        s->dir[k] = UINT32_MAX;
        s->out[k] = 0;
        s->ris[k] = 0;
        s->fal[k] = 0;
        s->intstat[k] = 0;
    }
    s->binten = 0;
    s->unpinned_logged = false;
    /* a change still being debounced is the board's: it lands now */
    for (int n = 0; n < TI_K3_GPIO_MAX_PINS; n++) {
        if (s->db_pend[n / 32] & BIT(n % 32)) {
            ti_k3_gpio_set_ext(s, n, s->db_val[n / 32] & BIT(n % 32));
        }
    }
    memset(s->db_pend, 0, sizeof(s->db_pend));
    timer_del(s->db_timer);
}

static void ti_k3_gpio_reset_exit(Object *obj, ResetType type)
{
    TIK3GpioState *s = TI_K3_GPIO(obj);

    ti_k3_gpio_update_all(s);
}

static void ti_k3_gpio_init(Object *obj)
{
    TIK3GpioState *s = TI_K3_GPIO(obj);

    memory_region_init_io(&s->mmio, obj, &ti_k3_gpio_ops, s, TYPE_TI_K3_GPIO,
                          TI_K3_GPIO_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    qdev_init_gpio_in(DEVICE(obj), ti_k3_gpio_set_input, TI_K3_GPIO_MAX_PINS);
    qdev_init_gpio_out(DEVICE(obj), s->pin_out, TI_K3_GPIO_MAX_PINS);
    qdev_init_gpio_out_named(DEVICE(obj), s->pad_out, "pad",
                             TI_K3_GPIO_MAX_PINS);
    qdev_init_gpio_out_named(DEVICE(obj), s->pin_irq, "pin-irq",
                             TI_K3_GPIO_MAX_PINS);
    qdev_init_gpio_out_named(DEVICE(obj), &s->lvl_irq, "lvl-irq", 1);
    s->db_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_gpio_db_expired, s);
}

static void ti_k3_gpio_realize(DeviceState *dev, Error **errp)
{
    TIK3GpioState *s = TI_K3_GPIO(dev);

    if (s->num_pins == 0 || s->num_pins > TI_K3_GPIO_MAX_PINS) {
        error_setg(errp, "num-pins must be 1..%d", TI_K3_GPIO_MAX_PINS);
        return;
    }
    if (s->num_bank_irqs == 0 || s->num_bank_irqs > TI_K3_GPIO_MAX_BANKS) {
        error_setg(errp, "num-bank-irqs must be 1..%d",
                   TI_K3_GPIO_MAX_BANKS);
        return;
    }
    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        uint64_t pu = k / 2 < ARRAY_SIZE(s->pull_up) ? s->pull_up[k / 2] : 0;
        uint32_t bits = k & 1 ? pu >> 32 : pu;

        if (bits & ~ti_k3_gpio_pinmask(s, k)) {
            error_setg(errp, "pull-up-%s: pin %d is not wired (num-pins %u)",
                       k < 2 ? "lo" : "hi",
                       32 * k + ctz32(bits & ~ti_k3_gpio_pinmask(s, k)),
                       s->num_pins);
            return;
        }
        /* the board level of undriven pins, before any reset */
        s->ext[k] = bits;
    }
    qdev_init_gpio_out_named(dev, s->bank_irq, "bank-irq", s->num_bank_irqs);
    for (unsigned i = 0; i < s->num_pins; i++) {
        g_autofree char *name = g_strdup_printf("pin%u", i);

        object_property_add(OBJECT(dev), name, "bool", NULL,
                            ti_k3_gpio_get_pin,
                            ti_k3_gpio_set_pin, NULL, NULL);
    }
}

/* The cached levels follow from the registers; nothing is sent. */
static int ti_k3_gpio_post_load(void *opaque, int version_id)
{
    TIK3GpioState *s = opaque;

    s->lvl = false;
    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        if (!s->grp_n) {
            uint32_t cut;       /* no pad_ctl: none */

            s->level[k] = ti_k3_gpio_pads(s, k, &cut);
        }
        s->lvl |= s->intstat[k] != 0;
    }
    return 0;
}

static bool ti_k3_gpio_db_needed(void *opaque)
{
    TIK3GpioState *s = opaque;

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        if (s->db_pend[k]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_k3_gpio_db = {
    .name = TYPE_TI_K3_GPIO "/debounce",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gpio_db_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(db_pend, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32_ARRAY(db_val, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_INT64_ARRAY(db_deadline, TIK3GpioState, TI_K3_GPIO_MAX_PINS),
        VMSTATE_TIMER_PTR(db_timer, TIK3GpioState),
        VMSTATE_END_OF_LIST()
    }
};

/*
 * With shared pads the cached levels depend on the other members, which
 * may not be loaded yet: they are migrated instead of recomputed.
 */
static bool ti_k3_gpio_shared_needed(void *opaque)
{
    return ((TIK3GpioState *)opaque)->grp_n != 0;
}

static const VMStateDescription vmstate_ti_k3_gpio_shared = {
    .name = TYPE_TI_K3_GPIO "/shared-pads",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gpio_shared_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(level, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_END_OF_LIST()
    }
};

/* The pins whose pad is muxed to another function (the SoC's state). */
static bool ti_k3_gpio_cut_needed(void *opaque)
{
    TIK3GpioState *s = opaque;

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        if (s->cut[k]) {
            return true;
        }
    }
    return false;
}

static int ti_k3_gpio_pre_load(void *opaque)
{
    TIK3GpioState *s = opaque;

    memset(s->cut, 0, sizeof(s->cut));  /* unless the subsection comes */
    return 0;
}

static const VMStateDescription vmstate_ti_k3_gpio_cut = {
    .name = TYPE_TI_K3_GPIO "/not-gpio-pads",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gpio_cut_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(cut, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_END_OF_LIST()
    }
};

/* Which pins something outside drives (so the pad's pull does not show). */
static bool ti_k3_gpio_drv_needed(void *opaque)
{
    TIK3GpioState *s = opaque;

    for (int k = 0; k < TI_K3_GPIO_NUM_SETS; k++) {
        if (s->drv[k]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_k3_gpio_drv = {
    .name = TYPE_TI_K3_GPIO "/outside-drive",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gpio_drv_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(drv, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_k3_gpio = {
    .name = TYPE_TI_K3_GPIO,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = ti_k3_gpio_pre_load,
    .post_load = ti_k3_gpio_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(dir, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32_ARRAY(out, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32_ARRAY(ris, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32_ARRAY(fal, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32_ARRAY(intstat, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_UINT32(binten, TIK3GpioState),
        VMSTATE_UINT32_ARRAY(ext, TIK3GpioState, TI_K3_GPIO_NUM_SETS),
        VMSTATE_BOOL(unpinned_logged, TIK3GpioState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_gpio_db,
        &vmstate_ti_k3_gpio_shared,
        &vmstate_ti_k3_gpio_drv,
        &vmstate_ti_k3_gpio_cut,
        NULL
    }
};

static const Property ti_k3_gpio_properties[] = {
    DEFINE_PROP_UINT32("num-pins", TIK3GpioState, num_pins,
                       TI_K3_GPIO_MAX_PINS),
    DEFINE_PROP_UINT32("num-bank-irqs", TIK3GpioState, num_bank_irqs,
                       TI_K3_GPIO_MAX_BANKS),
    DEFINE_PROP_UINT16("tisci-dev-id", TIK3GpioState, tisci_dev_id, 0),
    DEFINE_PROP_UINT64("pull-up-lo", TIK3GpioState, pull_up[0], 0),
    DEFINE_PROP_UINT64("pull-up-hi", TIK3GpioState, pull_up[1], 0),
};

static void ti_k3_gpio_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = ti_k3_gpio_realize;
    dc->vmsd = &vmstate_ti_k3_gpio;
    dc->desc = "TI K3 GPIO module";
    device_class_set_props(dc, ti_k3_gpio_properties);
    rc->phases.hold = ti_k3_gpio_reset_hold;
    rc->phases.exit = ti_k3_gpio_reset_exit;
}

static const TypeInfo ti_k3_gpio_types[] = {
    {
        .name          = TYPE_TI_K3_GPIO,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3GpioState),
        .instance_init = ti_k3_gpio_init,
        .class_init    = ti_k3_gpio_class_init,
    },
};

DEFINE_TYPES(ti_k3_gpio_types)
