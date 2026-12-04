/*
 * TI J784S4: the GPIO side of the pads (per-pin interrupts by VGPIO_SEL,
 * the PADCONFIG wake-up latch) and the GPIOMUX routers' outputs to the
 * R5 VIMs and the ESMs
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources
 * -------
 * - Pads: TI register workbook J784S4_Registers_Public_20250808.xlsx sheet
 *   76 (CTRL_MMR0): MAIN
 *   PADCONFIG0-71 at CTRL_MMR0 0x1c000 + 4 n (l.4914 on), WKUP PADCONFIG0-100
 *   (no 13, 25, 98, 99) at WKUP_CTRL_MMR0 0x1c000 + 4 n (l.11714 on):
 *   31 LOCK, 30 WKUP_EVT (R, set once the pin has seen a wake event), 29
 *   WKUP_EN, 8 WK_LVL_POL, 7 WK_LVL_EN (0: a wake on any change of the
 *   pin's input; 1: a wake while the pin equals WK_LVL_POL), 13:11
 *   DEBOUNCE_SEL, 5:4 VGPIO_SEL (picks the GPIO instance that serves the
 *   pad: MAIN 0-3 GPIO0/2/4/6, WKUP 0-1 WKUP_GPIO0/1, others reserved;
 *   it matters only with MUXMODE 7, the GPIO mode), 3:0 MUXMODE.
 * - GPIO pin -> pad: TI data sheet SPRSP79D Table 5-1 (Pin Attributes,
 *   ALY), generated into ti-j784s4-padmap.c.inc: MAIN GPIO0_0-63 on PADCONFIG0-63, GPIO0_64/65
 *   on 65/66; WKUP_GPIO0_0-70, 87, 88 on scattered WKUP pads. WKUP_GPIO0_71-86
 *   are the MCU_ADC0/1 inputs AIN0-7 on WKUP_PADCONFIG77-92 (the same
 *   table, p.49-51: mode "7 (1)", I; footnote (1): MUXMODE does not
 *   pick this pin's signal function),

 *   listed here, not in padmap.c.inc (its generator takes the "7 IO"
 *   balls); sheet 76 gives those 16 pads only LOCK, DEBOUNCE_SEL and
 *   VGPIO_SEL (l.70514-70799 of the model's ctrlmmr-regs.c.inc). TI's Linux 11.02.18 k3-j784s4-j742s2-evm-common.dtsi
 *   agrees where its comments name a GPIO (l.430 J784S4_IOPAD(0x020, ..,
 *   7) MCAN15_RX.GPIO0_8 = PADCONFIG8; wkup_pmx2 (0x4301c068) + 0x068
 *   WKUP_GPIO0_4 = WKUP_PADCONFIG52, + 0x090 WKUP_GPIO0_14 = 62, + 0x040
 *   MCU_SPI0_D1.WKUP_GPIO0_69 = 42).
 * - Per-pin interrupts: TRM SPRUJ52E §5.5.16.3 (GPIO virtualization): the
 *   same VGPIO_SEL fields pick which GPIO instance a pin's interrupt or
 *   event comes from; the instances' bank interrupts go through no such
 *   mux. Table 12-7: GPIO_0_INT[0:127],
 *   "Pulse". Which router input each pin's pulse reaches: TI's appendix
 *   (J784S4_Appendix_Public_20250628.xlsx, interrupt inputs) names only
 *   the bank inputs (GPIOMUX_INTRTR0 145-179, WKUP_GPIOMUX_INTRTR0
 *   103-117), and TISCI 12.02.03 interrupt_cfg.html marks inputs 0-144 and
 *   0-102 "Use TRM - Not managed by TISCI". Inferred: pin n's pulse is
 *   input n of its domain's router (the inputs below the first bank input,
 *   one per pin, numbered from 0). Only the per-pin interrupts TRM
 *   12.1.2.1.2 pins out leave the module: MAIN 0-127 (of which 0-65 have
 *   a pad), WKUP 0-83; the events of WKUP GPIOs 84-88 reach software
 *   through bank interrupt 5 only.
 * - Router outputs (appendix, 001-interrupts-inputs.csv): GPIOMUX_INTRTR0
 *   OUTP 0-15 -> every MAIN R5 core's VIM 396-411 (l.4849-4864 for
 *   R5FSS0_CORE0, and so on), 16-31 -> VIM 176-191 (l.4630-4645), 0-7 ->
 *   ESM0 events 664-671 (l.2483-2490); WKUP_GPIOMUX_INTRTR0 OUTP 0-15 ->
 *   both MCU R5FSS0 cores' VIM 124-139 (l.7415-7430, l.7699-7714), 16-31 ->
 *   every MAIN R5 core's VIM 488-503 (l.4935-4950), 8-15 -> WKUP_ESM0 events
 *   120-127 (l.2699-2706). Each keeps what it drove before (the GIC SPIs,
 *   MAIN2MCU_PLS_INTRTR0). Not wired: the outputs to the C7x CLEC, the
 *   NAVSS and MCU NAVSS INTAs and WKUP_TIFS0/HSM0 (no such inputs in the
 *   models).
 *
 * Behaviour
 * ---------
 * - The pulse on GPIO instance i's "pin-irq" n reaches the router input of
 *   pin n when the VGPIO_SEL of pin n's pad selects instance i (for a pin
 *   without a ball: when i is the domain's first instance, VGPIO_SEL's
 *   reset value).
 * - Wake-up latch: WKUP_EVT is set while WKUP_EN is set, on a change of
 *   the pad level (WK_LVL_EN 0) or while the level equals WK_LVL_POL
 *   (WK_LVL_EN 1, checked on a level change and on a register write). The
 *   pad level is the shared pad's (read from the domain's first GPIO
 *   instance's "pad" out-line): the external level, or the OUT bit of the
 *   instance VGPIO_SEL selects when it has the pin as an output. Inferred, the
 *   workbook says no more: writing WKUP_EN = 0 clears WKUP_EVT (TI's
 *   Linux pinctrl-single on AM65x, the one K3 driver of these bits, masks
 *   the wake interrupt by clearing WKUP_EN, pcs_irq_set()); the latch
 *   works whatever MUXMODE says (as the GPIO model sees every pad); LOCK
 *   keeps the register as it is (CTRL_MMR rw-wrtlock) but the latch still
 *   sets WKUP_EVT, a status the hardware drives.
 *
 * - Shared pads: GPIO0/2/4/6 share the MAIN pads, WKUP_GPIO0/1 the WKUP
 *   pads (ti_k3_gpio_share_pads()); the instance VGPIO_SEL selects drives
 *   the pad, every instance reads it (j784s4_pad_ctl()). A reserved
 *   VGPIO_SEL (WKUP 2, 3) selects no instance: the pad is an input only
 *   (inferred). A pin without a ball keeps a pad of its own per
 *   instance (nothing outside reaches it; pin<N> still drives it).
 * - Pinmux (TRM 12.1.2.2 Table 12-8 note 2; sheet 76 VGPIO_SEL "no
 *   effect if GPIO mode (muxmode=7) is not selected"): a pad whose
 *   MUXMODE is not 7 is no GPIO's: no instance drives it and the GPIO
 *   input of its pin reads 0 in every instance (TI_K3_GPIO_PADF_NOT_GPIO;
 *   ti-k3-gpio.c has the HW-VERIFY line for the input). Like TX_DIS and
 *   the pulls it acts only with the board's pad-electrical (below).
 * - The ADC pads (WKUP_PADCONFIG77-92, WKUP_GPIO0_71-86): no MUXMODE,
 *   TX_DIS or pull fields; the ADC's GPI mode drives them (ti-j784s4.c,
 *   MCU_ADCn_CTRL GPI_MODE_EN). Input-only pads: no GPIO output reaches
 *   them, whatever DIR says; VGPIO_SEL picks which of WKUP_GPIO0/1 sends
 *   the pin's per-pin interrupt (both read the pad), DEBOUNCE_SEL holds
 *   the level back as on any GPIO pad; LOCK as on every PADCONFIG.
 * - WKUP_GPIO0/1 clock stop (TRM 5.5.16.3; j784s4_wkup_gpio_clk()):
 *   while WKUP_PSC0 LPSC 3 (LPSC_wkup_gpio) is in Disable, the clock
 *   stop request, register accesses do not reach the two modules; with
 *   WKUP_CTRL_MMR0 WKUP_GPIO_CTRL bit 0 (WAKEN) set the modules keep a
 *   clock and still latch enabled edges ("lvl-irq" to the SMS), with it
 *   clear their clock is stopped and they detect nothing. Their clock is
 *   the one WKUP_GPIO_CLKSEL WAKE_CLK_SEL picks: with CLK_32K or
 *   CLK_12M_RC a pin transition is detected only once it has held 2 of
 *   its periods (j784s4_wkup_gpio_hold_ns()). Not modelled: the other
 *   states without a clock (SwRstDisable, the reset state of the PSC
 *   model: see the last HW-VERIFY(gpio) line below).
 * - Debounce: see j784s4_pad_debounce_ns(); the GPIO model holds a
 *   change back for the period (ti_k3_gpio_set_debounce_fn()).
 *
 * - The pad's driver and pulls (sheet 76: TX_DIS 21 "1 - Driver is
 *   disabled", PULLUDEN 16 active low, PULLTYPESEL 17 "1 - Pullup
 *   selected"): a GPIO output reaches its pad only with TX_DIS 0 (1 at
 *   reset), a pad nothing drives reads its pull. The board's
 *   pad-electrical=on|off|auto: auto (default) is on, but off where QEMU
 *   stands in for TI's R5 SPL (-kernel, tispl=: no SPL programs the
 *   board's pads); off: every pad drives, no pad pulls.
 * - GLOBAL_WUEN (WKUP_CTRL_MMR0 PMCTRL_IO_0 for the MCU/WKUP pads, _1 for
 *   the MAIN pads; sheet 76: "0 - All individual IO WUEN are gated"): no
 *   pad of the chain latches WKUP_EVT while it is 0; setting it latches
 *   the pads whose level condition already holds.
 * - IO daisy chain: any WKUP_EVT of a chain's pads is that chain's wake
 *   event for the low-power logic (ti_j784s4_pad_chain_evt(), used by
 *   ti-j784s4-lpm.c beside the board's "io-wake" lines).
 *
 * Readings to check on a real board (one line each, collected by the
 * project's tools/hw-verify-list.py into docs/hw-verify.md):
 * HW-VERIFY(gpio): GPIO pin n's per-pin interrupt is input n of its domain's GPIOMUX router; TI: the appendix names only the bank inputs (GPIOMUX_INTRTR0 145-179, WKUP 103-117), TISCI marks inputs 0-144 and 0-102 "Use TRM"; check: route router input n to a GIC SPI, toggle pin n with its edge and bank enabled, see which SPI fires
 * HW-VERIFY(gpio): WKUP_GPIO0/1 GPIOs 84-88 have no per-pin interrupt at the WKUP_GPIOMUX router, their events only reach bank interrupt 5; TI: TRM 12.1.2.1.2 says WKUP_GPIOu interrupts [84:143] are not pinned out, while TRM 5.5.16.3 reserves only WKUP_GPIOu_[89:143] and data sheet SPRSP79D Table 5-1 gives WKUP_GPIO0_87 and _88 a ball; check: route WKUP_GPIOMUX_INTRTR0 input 87 to output 16 (`mw.l 0x42200044 0x00010057`, GIC INTID 960), enable a rising edge on WKUP_GPIO0_87 (SET_RIS_TRIG45 at 0x42110074 bit 23, BINTEN 0x42110008 bit 5) and raise the ball: the model is right if INTID 960 stays idle while bank 5's interrupt (router input 108) fires
 * HW-VERIFY(gpio): a reserved WKUP VGPIO_SEL value (2, 3) lets no instance drive the pad; TI: sheet 76 says values 2-3 are reserved, silent on what the GPIO modules then see; check: write VGPIO_SEL 2 on a WKUP pad, drive the GPIO output and read the ball
 * HW-VERIFY(gpio): IN_DATA reads the pad whatever RXACTIVE says; TI: sheet 76 RXACTIVE 0 turns the receiver off, silent
 on the value the GPIO then reads; check: drive a ball high with RXACTIVE 0 and read IN_DATA
 * HW-VERIFY(gpio): every GPIO pad has the debounce logic, and it holds back only levels from outside, not the GPIO's own output; TI: TRM 5.1.2.15 says debounce is not associated with all signals of a pad, without a list; check: set DEBOUNCE_SEL and DBOUNCE_CFG on several GPIO pads, time an edge interrupt against the input edge
 * HW-VERIFY(gpio): writing WKUP_EN = 0 clears WKUP_EVT, and nothing else does; TI: sheet 76 gives WKUP_EVT as read-only, set by a wake event on the pin, silent on how it clears; check: latch an event, then write WKUP_EN 0 and 1 and read bit 30
 * HW-VERIFY(gpio): WKUP_EVT latches while the SoC runs (no deep sleep or IO isolation needed), at once on a change of the pad, without a WUCLK_CTRL pulse to latch the pad state first; TI: sheet 76 WK_LVL_EN 0 wakes on a change of the pin's input, PMCTRL_IO WUCLK_CTRL 1 resets the daisy chain and has it latch the present pad states and WUEN inputs, silent on the sequence; check: with WKUP_EN and GLOBAL_WUEN set and no isolation, toggle the ball and read bit 30, with and without a WUCLK_CTRL 1-0 pulse
 * HW-VERIFY(gpio): GLOBAL_WUEN 0 keeps a pad from latching WKUP_EVT, MAIN pads by PMCTRL_IO_1 and MCU/WKUP pads by PMCTRL_IO_0; TI: sheet 76 GLOBAL_WUEN 0 gates every pad's own WUEN, PMCTRL_IO_0 covers the safety-island pads and PMCTRL_IO_1 the VD_CORE (main SoC) pads, silent on whether the pad's own latch is gated or only the chain; check: WKUP_EN 1, GLOBAL_WUEN 0, toggle the ball, read bit 30
 * HW-VERIFY(gpio): on the ADC pads (WKUP_PADCONFIG77-92) VGPIO_SEL picks the instance whose per-pin interrupt leaves for WKUP_GPIO0_71-83, both WKUP_GPIO0 and WKUP_GPIO1 read the pad, DEBOUNCE_SEL holds it back, and a GPIO set as an output does not drive it; TI: data sheet SPRSP79D Table 5-1 gives these pins as inputs (I) with mode "7 (1)", sheet 76 gives these pads VGPIO_SEL and DEBOUNCE_SEL, silent on how they act there; check: MCU_ADC0_CTRL GPI_MODE_EN 1 (0x40F040B0 bit 16), 1.8 V on MCU_ADC0_AIN0, read bit 7 of IN_DATA45 of WKUP_GPIO0 (0x42110070) and WKUP_GPIO1 (0x42100070); then WKUP_GPIO0 DIR45 bit 7 0 and CLR_DATA45 bit 7: still 1
 * HW-VERIFY(gpio): a pad whose LOCK bit is set still latches WKUP_EVT; TI: sheet 76 LOCK "locked from further writes", silent on the status bit; check: set LOCK with WKUP_EN, toggle the ball, read bit 30
 * HW-VERIFY(gpio): a WKUP_GPIO0/1 pin transition held shorter than 2 periods of the WAKE_CLK_SEL clock (CLK_32K, CLK_12M_RC) is never detected, one held 2 nominal periods (61035 ns, 160 ns) always, in every clock state, the pad's debounce period applying if longer; TI: TRM 5.5.16.3 asks for 2 maximum periods "to ensure proper detection" in DeepSleep, process variance of the RC clocks included, and sheet 76 says WAKE_CLK_SEL must be MCU_SYSCLK0/8 while the VBUS interface is enabled; check: in the WAKEN clock stop with WAKE_CLK_SEL 2, pulse WKUP_GPIO0_0 for 30 us and for 70 us and read INTSTAT once clocked again
 * HW-VERIFY(gpio): the registers of a GPIO module answer and work while its TISCI device is off (LPSC in SwRstDisable; for WKUP_GPIO0/1 only the Disable state, the clock stop request of TRM 5.5.16.3, blocks them); TI: TRM Table 12-6 lists the module's clock and reset, silent on an access with the LPSC off; check: turn GPIO2 off with TISCI SET_DEVICE and read its PID
 *
 * - Deep sleep (sheet 76 PADCONFIG DS_EN, DSOUT_VAL, DSOUT_DIS,
 *   DS_PULLUD_EN, DS_PULLTYPE_SEL, FORCE_DS_EN; WKUP_CTRL_MMR0
 *   DEEPSLEEP_CTRL FORCE_DS_MAIN/_WKUP): a pad is in deep-sleep mode
 *   while its FORCE_DS_EN or its domain's DEEPSLEEP_CTRL bit is 1 (the
 *   DMSC's own gating never opens in the model: no deep-sleep mode with
 *   the pads powered is modelled, ti-j784s4-lpm.c); then DS_EN 1 forces
 *   the pad to DSOUT_VAL, or with DSOUT_DIS to no driver and the off-mode
 *   pull, DS_EN 0 keeps what it drove at entry (j784s4_pad_ctl()).
 *
 * HW-VERIFY(gpio): PADCONFIG FORCE_DS_EN 1 alone, or DEEPSLEEP_CTRL FORCE_DS_MAIN (MAIN pads) / FORCE_DS_WKUP (MCU/WKUP pads) alone, puts a pad in deep-sleep mode while the SoC runs, and the GPIO's IN_DATA reads the pad's deep-sleep level; TI: sheet 76 FORCE_DS_EN "1 - Activate Deep Sleep pad controls (override DMSC gating logic)", DEEPSLEEP_CTRL "Force all MAIN IOs into deepsleep mode when set", DS_EN "1 - IO state is forced to OFF mode value when Deep Sleep mode is active", silent on whether the two forces are needed together and on what the receiver sees; check: GPIO0_10 (PADCONFIG10 0x0011C028) as GPIO output 0 with the driver on, then mw.l 0x0011C028 0x05048007 (DS_EN, DSOUT_VAL 1, FORCE_DS_EN, RXACTIVE): the model is right if the ball goes high and IN_DATA01 (0x00600020) bit 10 reads 1
 * HW-VERIFY(gpio): in deep-sleep mode a MAIN pad with DS_EN 1 and DSOUT_DIS 1 keeps its ordinary pull (PULLUDEN, PULLTYPESEL), having no DS_PULLUD_EN / DS_PULLTYPE_SEL; a DS_EN 0 pad freezes only its driver and level, its pull follows the fields; TI: sheet 76 gives the DS pull fields on the WKUP_CTRL_MMR0 pads only (bits 28:27 reserved on CTRL_MMR0), silent on the MAIN pads' off-mode pull; check: MAIN pad with DS_EN 1, DSOUT_DIS 1, FORCE_DS_EN 1 and PULLTYPESEL 1, ball open: read it high
 *
 * Not modelled (each logged once under -d unimp when software sets it):
 * the isolation controls (ISO_BYP, ISO_OVR); the pads are not frozen by IO
 * isolation (PMCTRL_IO_0/1 ISO_CTRL: status only, ti-j784s4.c).
 * RXACTIVE: a GPIO pin's pad has its receiver on whatever it says.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/arm/ti-j784s4.h"
#include "hw/core/irq.h"
#include "hw/core/split-irq.h"
#include "hw/core/qdev-properties.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "trace.h"

#include "ti-j784s4-padmap.c.inc"

#define PAD_FIRST           0x1c000
#define PAD_MAIN_NUM        72
#define PAD_WKUP_NUM        TI_J784S4_PAD_WKUP_NUM
#define PAD_LOCK            (1u << 31)
#define PAD_WKUP_EVT        (1u << 30)
#define PAD_WKUP_EN         (1u << 29)
/* the deep-sleep controls (sheet 76; DS_PULL* on the WKUP pads only) */
#define PAD_DS_PULLTYPE_SEL (1u << 28)      /* 1: off-mode pull-up */
#define PAD_DS_PULLUD_EN    (1u << 27)      /* active low */
#define PAD_DSOUT_VAL       (1u << 26)
#define PAD_DSOUT_DIS       (1u << 25)
#define PAD_DS_EN           (1u << 24)
#define PAD_FORCE_DS_EN     (1u << 15)
#define PAD_ISO_FIELDS      ((1u << 23) | (1u << 22))
#define PAD_TX_DIS          (1u << 21)
#define PAD_PULLTYPESEL     (1u << 17)
#define PAD_PULLUDEN        (1u << 16)      /* active low */
#define PAD_DEBOUNCE_SEL    (7u << 11)
#define PAD_WK_LVL_POL      (1u << 8)
#define PAD_WK_LVL_EN       (1u << 7)
#define PAD_VGPIO_SEL(v)    (((v) >> 4) & 3)
#define PAD_MUXMODE(v)      ((v) & 0xf)
#define PAD_MUXMODE_GPIO    7
/* WKUP_CTRL_MMR0 WKUP_GPIO_CTRL (sheet 76: bit 0 WAKEN), WKUP_PSC0 */
#define J784S4_WKUP_GPIO_CTRL   0x4020
#define J784S4_LPSC_WKUP_GPIO   3
/* WKUP_CTRL_MMR0 WKUP_GPIO_CLKSEL (sheet 76: WAKE_CLK_SEL 1:0) */
#define J784S4_WKUP_GPIO_CLKSEL 0x8070
#define PSC_STATE_DISABLE       2
#define J784S4_DBOUNCE_CFG(k)   (0x4084 + 4 * ((k) - 1))
/* WKUP_CTRL_MMR0 PMCTRL_IO_0 (the MCU/WKUP IOs), _1 (the MAIN IOs) */
#define J784S4_PMCTRL_IO(wkup)  ((wkup) ? 0x14084 : 0x14088)
/* WKUP_CTRL_MMR0 DEEPSLEEP_CTRL: FORCE_DS_MAIN 8, FORCE_DS_WKUP 0 */
#define J784S4_DEEPSLEEP_CTRL   0x18160
#define DEEPSLEEP_FORCE_DS(wkup) ((wkup) ? 1u : 1u << 8)
/* TIJ784S4State.pad_ds[][]: in deep sleep; at entry driving, its level */
#define PAD_DS_IN           1u
#define PAD_DS_DRV          2u
#define PAD_DS_HI           4u
#define PMCTRL_GLOBAL_WUEN      (1u << 16)
/*
 * The per-pin interrupts that leave a GPIO module (TRM SPRUJ52E
 * 12.1.2.1.2: GPIOn interrupts [128:143], WKUP_GPIOu interrupts [84:143]
 * are not pinned out; Table 12-7 GPIO_0_INT[0:127]).
 */
#define J784S4_GPIO_PIN_IRQS_MAIN   128
#define J784S4_GPIO_PIN_IRQS_WKUP   84
/* WKUP_GPIO0_71-86 = MCU_ADC0/1_AIN0-7 on WKUP_PADCONFIG77-92 (above) */
#define J784S4_ADC_GPIO_FIRST       71
#define J784S4_ADC_PAD_FIRST        77
#define J784S4_ADC_PADS             16

/* the GPIO instances of each domain, in VGPIO_SEL order */
static const int j784s4_pad_inst[2][4] = {
    { TI_J784S4_GPIO_MAIN0, TI_J784S4_GPIO_MAIN2, TI_J784S4_GPIO_MAIN4,
      TI_J784S4_GPIO_MAIN6 },
    { TI_J784S4_GPIO_WKUP0, TI_J784S4_GPIO_WKUP1, -1, -1 },
};

static bool j784s4_pad_wkup(int inst)
{
    return inst >= TI_J784S4_GPIO_WKUP0;
}

static TIK3CtrlMmrState *j784s4_pad_mmr(TIJ784S4State *s, bool wkup)
{
    return wkup ? &s->wkup_ctrlmmr : TI_K3_CTRLMMR(s->main_ctrlmmr);
}

/* Is WKUP pad @pad one of the ADC inputs' (no MUXMODE, input only)? */
static bool j784s4_adc_pad(bool wkup, int pad)
{
    return wkup && pad >= J784S4_ADC_PAD_FIRST &&
           pad < J784S4_ADC_PAD_FIRST + J784S4_ADC_PADS;
}

/* Pad of GPIO pin @pin of instance @inst; -1: the pin has no ball. */
static int j784s4_pin_pad(int inst, unsigned pin)
{
    if (j784s4_pad_wkup(inst)) {
        if (pin >= J784S4_ADC_GPIO_FIRST &&
            pin < J784S4_ADC_GPIO_FIRST + J784S4_ADC_PADS) {
            return J784S4_ADC_PAD_FIRST + pin - J784S4_ADC_GPIO_FIRST;
        }
        return pin < ARRAY_SIZE(j784s4_wkup_gpio_pad) &&
               j784s4_wkup_gpio_pad[pin] != 0xff ?
               j784s4_wkup_gpio_pad[pin] : -1;
    }
    return pin < ARRAY_SIZE(j784s4_main_gpio_pad) &&
           j784s4_main_gpio_pad[pin] != 0xff ? j784s4_main_gpio_pad[pin] : -1;
}

static uint32_t j784s4_pad_reg(TIJ784S4State *s, bool wkup, int pad)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(j784s4_pad_mmr(s, wkup), PAD_FIRST + 4 * pad, &v);
    return v;
}

/* Does the VGPIO_SEL of @inst's pin @pin select @inst? */
static bool j784s4_pin_selected(TIJ784S4State *s, int inst, unsigned pin)
{
    bool wkup = j784s4_pad_wkup(inst);
    int pad = j784s4_pin_pad(inst, pin);

    if (pad < 0) {
        return inst == j784s4_pad_inst[wkup][0];
    }
    return j784s4_pad_inst[wkup][PAD_VGPIO_SEL(j784s4_pad_reg(s, wkup, pad))]
           == inst;
}

/*
 * Do TX_DIS and the pulls act (the board's pad-electrical)? By default
 * as on the hardware, but not where QEMU stands in for TI's R5 SPL
 * (spl_standin, the board's spl-standin; by default a direct -kernel or
 * tispl= boot with no tiboot3=): there no SPL has programmed the
 * board's pads, and the stand-in leaves every pad driving rather than
 * copy a board's pin table (the less work of the two, and right for
 * every board).
 */
static bool j784s4_pad_electrical(TIJ784S4State *s)
{
    return s->pad_electrical == ON_OFF_AUTO_ON ||
           (s->pad_electrical == ON_OFF_AUTO_AUTO && !s->spl_standin);
}

/* Is @pad (PADCONFIG value @v) in deep-sleep mode? */
static bool j784s4_pad_ds_mode(TIJ784S4State *s, bool wkup, uint32_t v)
{
    uint32_t d = 0;

    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_DEEPSLEEP_CTRL, &d);
    return (v & PAD_FORCE_DS_EN) || (d & DEEPSLEEP_FORCE_DS(wkup));
}

/* The GPIO pin of @wkup's domain on @pad, or -1. */
static int j784s4_pad_pin(bool wkup, int pad)
{
    const uint8_t *map = wkup ? j784s4_wkup_gpio_pad : j784s4_main_gpio_pad;
    unsigned n = wkup ? ARRAY_SIZE(j784s4_wkup_gpio_pad) :
                        ARRAY_SIZE(j784s4_main_gpio_pad);

    for (unsigned pin = 0; pin < n; pin++) {
        if (map[pin] == pad) {
            return pin;
        }
    }
    return -1;
}

/*
 * What @pad (PADCONFIG value @v) drives now: PAD_DS_DRV with PAD_DS_HI
 * when the GPIO its VGPIO_SEL selects has the pin as an output that
 * reaches the pad, else 0 (as j784s4_pad_ctl() and ti_k3_gpio_pads()).
 */
static uint8_t j784s4_pad_drive_now(TIJ784S4State *s, bool wkup, int pad,
                                    uint32_t v)
{
    bool el = j784s4_pad_electrical(s);
    int pin = j784s4_pad_pin(wkup, pad);
    int inst = j784s4_pad_inst[wkup][PAD_VGPIO_SEL(v)];
    TIK3GpioState *g;

    if (pin < 0 || inst < 0 || (el && (v & PAD_TX_DIS)) ||
        (el && PAD_MUXMODE(v) != PAD_MUXMODE_GPIO)) {
        return 0;
    }
    g = &s->gpio[inst];
    if (g->dir[pin / 32] & BIT(pin % 32)) {
        return 0;
    }
    return PAD_DS_DRV | (g->out[pin / 32] & BIT(pin % 32) ? PAD_DS_HI : 0);
}

/*
 * Takes @pad's deep-sleep state: on entry (FORCE_DS_EN or DEEPSLEEP_CTRL
 * set) what it drives is kept, the state DS_EN 0 holds; on exit cleared.
 */
static void j784s4_pad_ds_update(TIJ784S4State *s, bool wkup, int pad)
{
    uint32_t v = j784s4_pad_reg(s, wkup, pad);
    uint8_t *h = &s->pad_ds[wkup][pad];

    if (!j784s4_pad_ds_mode(s, wkup, v)) {
        *h = 0;
    } else if (!(*h & PAD_DS_IN)) {
        *h = PAD_DS_IN | j784s4_pad_drive_now(s, wkup, pad, v);
        trace_ti_j784s4_pad_ds(wkup ? "wkup" : "main", pad, *h);
    }
}

void ti_j784s4_pad_ds_sync(TIJ784S4State *s, bool reset)
{
    for (int wkup = 0; wkup < 2; wkup++) {
        int n = wkup ? PAD_WKUP_NUM : PAD_MAIN_NUM;

        for (int pad = 0; pad < n; pad++) {
            if (reset) {
                s->pad_ds[wkup][pad] = 0;
            }
            j784s4_pad_ds_update(s, wkup, pad);
        }
        ti_k3_gpio_pads_changed(&s->gpio[j784s4_pad_inst[wkup][0]]);
    }
}

/*
 * The pulls of @pad (PADCONFIG value @v) as TI_K3_GPIO_PADF_* bits; in
 * deep sleep (@ds) a WKUP pad's off-mode pull (DS_PULLUD_EN active low,
 * DS_PULLTYPE_SEL), the MAIN pads having no such fields their own.
 */
static unsigned j784s4_pad_pulls(TIJ784S4State *s, bool wkup, uint32_t v,
                                 bool ds)
{
    if (ds && wkup) {
        return v & PAD_DS_PULLUD_EN ? 0 :
               v & PAD_DS_PULLTYPE_SEL ? TI_K3_GPIO_PADF_PULL_UP :
                                         TI_K3_GPIO_PADF_PULL_DOWN;
    }
    if (!j784s4_pad_electrical(s) || (v & PAD_PULLUDEN)) {
        return 0;
    }
    return v & PAD_PULLTYPESEL ? TI_K3_GPIO_PADF_PULL_UP :
                                 TI_K3_GPIO_PADF_PULL_DOWN;
}

/*
 * pad_ctl of the GPIO model: the VGPIO_SEL of @pin's pad. In deep-sleep
 * mode (sheet 76: PADCONFIG FORCE_DS_EN "Activate Deep Sleep pad
 * controls", DEEPSLEEP_CTRL FORCE_DS_MAIN/WKUP "Force all MAIN/WKUP IOs
 * into deepsleep mode") a DS_EN 1 pad drives DSOUT_VAL, or with
 * DSOUT_DIS 1 nothing and takes its off-mode pull ("IO state is forced
 * to OFF mode value"); a DS_EN 0 pad keeps what it drove at entry ("IO
 * keeps its previous state"): the GPIO's later DIR or OUT do not reach
 * it. Every member reads that level (no GPIO drives the pad).
 */
static int j784s4_pad_ctl(void *opaque, TIK3GpioState *g, int pin,
                          unsigned *flags)
{
    TIJ784S4State *s = opaque;
    int inst = g - s->gpio;
    bool wkup = j784s4_pad_wkup(inst);
    int pad = j784s4_pin_pad(inst, pin);
    uint32_t v;
    uint8_t h;
    int sel;

    if (pad < 0) {
        return TI_K3_GPIO_PAD_OWN;
    }
    v = j784s4_pad_reg(s, wkup, pad);
    if (j784s4_adc_pad(wkup, pad)) {
        /* an input-only pad with no MUXMODE, TX_DIS or pulls */
        *flags |= TI_K3_GPIO_PADF_TX_DIS;
        return PAD_VGPIO_SEL(v);
    }
    h = s->pad_ds[wkup][pad];
    if (h & PAD_DS_IN) {
        bool drv = v & PAD_DS_EN ? !(v & PAD_DSOUT_DIS) : h & PAD_DS_DRV;
        bool hi = v & PAD_DS_EN ? v & PAD_DSOUT_VAL : h & PAD_DS_HI;

        *flags |= drv ? TI_K3_GPIO_PADF_DRIVE |
                        (hi ? TI_K3_GPIO_PADF_DRIVE_HI : 0) :
                        TI_K3_GPIO_PADF_TX_DIS |
                        j784s4_pad_pulls(s, wkup, v, v & PAD_DS_EN);
    } else {
        if (j784s4_pad_electrical(s) && (v & PAD_TX_DIS)) {
            *flags |= TI_K3_GPIO_PADF_TX_DIS;
        }
        *flags |= j784s4_pad_pulls(s, wkup, v, false);
    }
    if (j784s4_pad_electrical(s) && PAD_MUXMODE(v) != PAD_MUXMODE_GPIO) {
        /* not a GPIO's pad: VGPIO_SEL has no effect (sheet 76) */
        *flags |= TI_K3_GPIO_PADF_NOT_GPIO;
        return TI_K3_GPIO_PAD_NONE;
    }
    sel = PAD_VGPIO_SEL(v);
    return j784s4_pad_inst[wkup][sel] < 0 ? TI_K3_GPIO_PAD_NONE : sel;
}

/*
 * The clock of WKUP_GPIO0/1 (TRM 5.5.16.3): the LPSC's clock stop request
 * (Disable) blocks the register accesses; it stops the modules' clock
 * unless WKUP_GPIO_CTRL WAKEN keeps them clocked for wake-up events.
 */
static int j784s4_wkup_gpio_clk(void *opaque, TIK3GpioState *g)
{
    TIJ784S4State *s = opaque;
    uint32_t v = 0;

    if (ti_k3_psc_module_state(&s->wkup_psc, J784S4_LPSC_WKUP_GPIO) !=
        PSC_STATE_DISABLE) {
        return TI_K3_GPIO_CLK_ON;
    }
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_GPIO_CTRL, &v);
    return v & 1 ? TI_K3_GPIO_CLK_WAKE : TI_K3_GPIO_CLK_STOPPED;
}

/*
 * How long a transition on a WKUP_GPIO0/1 pin must hold to be detected
 * (TRM SPRUJ52E 5.5.16.3: "at least 2 of the selected functional clock
 * (CLK_32K or CLK_12M_RC) maximum periods"): WKUP_GPIO_CLKSEL
 * WAKE_CLK_SEL (sheet 76) 0, 1 MCU_SYSCLK0 / 8, 2 CLK_32K (32.768 kHz,
 * as Table 5-10), 3 CLK_12M_RC (12.5 MHz, TRM 5.4.5.2); 0 for
 * MCU_SYSCLK0 / 8, whose periods the model does not time.
 */
static int64_t j784s4_wkup_gpio_hold_ns(TIJ784S4State *s)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_GPIO_CLKSEL, &v);
    switch (v & 3) {
    case 2:
        return muldiv64(2, NANOSECONDS_PER_SECOND, 32768);
    case 3:
        return muldiv64(2, NANOSECONDS_PER_SECOND, 12500000);
    }
    return 0;
}

/* Is the wake-up enable of @wkup's pads let through (GLOBAL_WUEN)? */
static bool j784s4_pad_wuen(TIJ784S4State *s, bool wkup)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_PMCTRL_IO(wkup), &v);
    return v & PMCTRL_GLOBAL_WUEN;
}

/*
 * The wake event of @wkup's IO daisy chain: any of its pads' WKUP_EVT,
 * to the low-power logic (ti-j784s4-lpm.c: PMIC_WAKE in IO_ONLY_PLUS_DDR).
 */
bool ti_j784s4_pad_chain_evt(TIJ784S4State *s, int chain)
{
    bool wkup = chain == 0;
    int n = wkup ? PAD_WKUP_NUM : PAD_MAIN_NUM;

    for (int pad = 0; pad < n; pad++) {
        if (j784s4_pad_reg(s, wkup, pad) & PAD_WKUP_EVT) {
            return true;
        }
    }
    return false;
}

static void j784s4_pad_chain_update(TIJ784S4State *s, bool wkup)
{
    ti_j784s4_lpm_pmic_wake_update(s);
}

/* Sets WKUP_EVT of @pad if its wake-up condition holds. */
static void j784s4_pad_check(TIJ784S4State *s, bool wkup, int pad,
                             bool level, bool changed)
{
    uint32_t v = j784s4_pad_reg(s, wkup, pad);
    bool hit;

    if (!(v & PAD_WKUP_EN) || (v & PAD_WKUP_EVT) ||
        !j784s4_pad_wuen(s, wkup)) {
        return;
    }
    hit = v & PAD_WK_LVL_EN ? level == !!(v & PAD_WK_LVL_POL) : changed;
    if (hit) {
        ti_k3_ctrlmmr_rw_force(j784s4_pad_mmr(s, wkup), PAD_FIRST + 4 * pad,
                               PAD_WKUP_EVT, PAD_WKUP_EVT);
        trace_ti_j784s4_pad_wake(wkup ? "wkup" : "main", pad, level);
        j784s4_pad_chain_update(s, wkup);
    }
}

/* GPIO instance n / 144's "pad" out-line n % 144 changed. */
static void j784s4_pad_level(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    int inst = n / TI_K3_GPIO_MAX_PINS;
    unsigned pin = n % TI_K3_GPIO_MAX_PINS;
    int pad = j784s4_pin_pad(inst, pin);

    /* every member reads the shared pad: the domain's first one tells */
    if (pad >= 0 && inst == j784s4_pad_inst[j784s4_pad_wkup(inst)][0]) {
        j784s4_pad_check(s, j784s4_pad_wkup(inst), pad, level, true);
    }
}

/* GPIO instance n / 144's "pin-irq" n % 144: to its router if selected. */
static void j784s4_pad_pin_irq(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    int inst = n / TI_K3_GPIO_MAX_PINS;
    unsigned pin = n % TI_K3_GPIO_MAX_PINS;
    bool wkup = j784s4_pad_wkup(inst);

    if (j784s4_pin_selected(s, inst, pin)) {
        if (level) {
            trace_ti_j784s4_pad_pin_irq(inst, pin);
        }
        qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->intr[wkup ?
                                                      TI_J784S4_INTR_WKUP_GPIO :
                                                      TI_J784S4_INTR_MAIN_GPIO]),
                                      pin), level);
    }
}

/* The level of @pad (shared: the domain's first instance reads it). */
static bool j784s4_pad_get_level(TIJ784S4State *s, bool wkup, int pad,
                                 bool *level)
{
    const uint8_t *map = wkup ? j784s4_wkup_gpio_pad : j784s4_main_gpio_pad;
    unsigned n = wkup ? ARRAY_SIZE(j784s4_wkup_gpio_pad) :
                        ARRAY_SIZE(j784s4_main_gpio_pad);
    int inst = j784s4_pad_inst[wkup][0];

    if (j784s4_adc_pad(wkup, pad)) {
        unsigned pin = J784S4_ADC_GPIO_FIRST + pad - J784S4_ADC_PAD_FIRST;

        *level = s->gpio[inst].level[pin / 32] & BIT(pin % 32);
        return true;
    }
    for (unsigned pin = 0; pin < n; pin++) {
        if (map[pin] == pad) {
            *level = s->gpio[inst].level[pin / 32] & BIT(pin % 32);
            return true;
        }
    }
    return false;
}

void ti_j784s4_pad_written(TIJ784S4State *s, bool wkup, hwaddr offset,
                           uint32_t value)
{
    int pad = (offset - PAD_FIRST) / 4;
    bool level;

    if (offset < PAD_FIRST || offset & 3 ||
        pad >= (wkup ? PAD_WKUP_NUM : PAD_MAIN_NUM)) {
        return;
    }
    /* FORCE_DS_EN may have put the pad in or out of deep sleep */
    j784s4_pad_ds_update(s, wkup, pad);
    /* VGPIO_SEL may have moved the pad to another instance */
    ti_k3_gpio_pads_changed(&s->gpio[j784s4_pad_inst[wkup][0]]);
    if ((value & PAD_ISO_FIELDS) && !(s->pad_logged & BIT(2 + wkup))) {
        s->pad_logged |= BIT(2 + wkup);
        qemu_log_mask(LOG_UNIMP, "ti-j784s4: %s PADCONFIG%d: 0x%08x sets "
                      "isolation controls, not modelled (no isolated "
                      "pad state; logged once per domain)\n",
                      wkup ? "WKUP" : "MAIN", pad, value);
    }
    if (!(value & PAD_WKUP_EN)) {
        if (value & PAD_WKUP_EVT) {
            ti_k3_ctrlmmr_rw_force(j784s4_pad_mmr(s, wkup), offset, 0,
                                   PAD_WKUP_EVT);
            j784s4_pad_chain_update(s, wkup);
        }
        return;
    }
    if ((value & PAD_WK_LVL_EN) &&
        j784s4_pad_get_level(s, wkup, pad, &level)) {
        j784s4_pad_check(s, wkup, pad, level, false);
    }
}

/*
 * PMCTRL_IO_0/1 written: with GLOBAL_WUEN now set, the pads of the chain
 * whose level wake-up condition already holds latch their event.
 */
void ti_j784s4_pad_wuen_written(TIJ784S4State *s, bool wkup)
{
    int n = wkup ? PAD_WKUP_NUM : PAD_MAIN_NUM;
    bool level;

    if (!j784s4_pad_wuen(s, wkup)) {
        return;
    }
    for (int pad = 0; pad < n; pad++) {
        uint32_t v = j784s4_pad_reg(s, wkup, pad);

        if ((v & PAD_WKUP_EN) && (v & PAD_WK_LVL_EN) &&
            j784s4_pad_get_level(s, wkup, pad, &level)) {
            j784s4_pad_check(s, wkup, pad, level, false);
        }
    }
}

/*
 * Debounce period of GPIO pin @pin of @g (TRM SPRUJ52E 5.1.2.15): its
 * pad's DEBOUNCE_SEL k (1-6) selects WKUP_CTRL_MMR0 DBOUNCE_CFGk
 * (0x43004084 + 4 (k - 1), sheet 76), whose DB_CFG 5:0 gives the period of
 * Table 5-10's GPIO case: 0 bypassed, 1-21 (n + 1) x 32 and 22-31 (n - 21)
 * x 512 cycles of 32.768 kHz, 32-53 (n - 31) and 54-63 (n - 53) x 512
 * cycles of 20 MHz (1.95 ms, 15.63 ms, 0.05 us, 25.6 us at the first of
 * each run, as the table lists). Every GPIO pad is taken to have the
 * debounce logic (the TRM: "not associated with all signals that can be
 * multiplexed on a pad", without a list: inferred).
 */
static int64_t j784s4_pad_debounce_ns(void *opaque, TIK3GpioState *g,
                                      int pin)
{
    TIJ784S4State *s = opaque;
    int inst = g - s->gpio;
    int pad = j784s4_pin_pad(inst, pin);
    bool wkup = j784s4_pad_wkup(inst);
    int64_t d = pad < 0 ? 0 :
                ti_j784s4_pad_debounce_period_ns(s, wkup, pad);

    /* WKUP_GPIO0/1 on a slow clock: the 2-period hold (TRM 5.5.16.3) */
    return wkup ? MAX(d, j784s4_wkup_gpio_hold_ns(s)) : d;
}

/* The debounce period PADCONFIG @pad (WKUP or MAIN) selects; 0: bypassed */
int64_t ti_j784s4_pad_debounce_period_ns(TIJ784S4State *s, bool wkup,
                                         int pad)
{
    uint32_t k, cfg = 0;

    k = (j784s4_pad_reg(s, wkup, pad) & PAD_DEBOUNCE_SEL) >> 11;
    if (k < 1 || k > 6) {
        return 0;
    }
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_DBOUNCE_CFG(k), &cfg);
    cfg &= 0x3f;
    if (cfg == 0) {
        return 0;
    } else if (cfg <= 21) {
        return muldiv64((cfg + 1) * 32, NANOSECONDS_PER_SECOND, 32768);
    } else if (cfg <= 31) {
        return muldiv64((cfg - 21) * 512, NANOSECONDS_PER_SECOND, 32768);
    } else if (cfg <= 53) {
        return (cfg - 31) * 50;
    }
    return (cfg - 53) * 512 * 50;
}

/*
 * Output @out of router @router also to @sink (beside what it drives,
 * through a two-line split).
 */
static bool j784s4_router_add_sink(TIJ784S4State *s, int router,
                                   unsigned out, qemu_irq sink,
                                   const char *what, Error **errp)
{
    DeviceState *ir = DEVICE(&s->intr[router]);
    qemu_irq old = qdev_get_gpio_out_connector(ir, NULL, out);
    g_autofree char *name = g_strdup_printf("%s-split", what);
    DeviceState *split;

    if (!old) {
        qdev_connect_gpio_out(ir, out, sink);
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", 2);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out(ir, out, qdev_get_gpio_in(split, 0));
    qdev_connect_gpio_out(split, 0, old);
    qdev_connect_gpio_out(split, 1, sink);
    return true;
}

static bool j784s4_gpiomux_outputs(TIJ784S4State *s, Error **errp)
{
    char what[64];
    bool ok = true;

    /* MAIN R5 cores: s->r5[2..] (the MCU R5FSS0's are 0 and 1) */
    for (unsigned c = 2; ok && c < s->r5f_num; c++) {
        DeviceState *vim = DEVICE(&s->r5[c].vim);

        for (unsigned j = 0; ok && j < 32; j++) {
            snprintf(what, sizeof(what), "main-gpio-intr-out%u-r5-%u", j, c);
            ok = j784s4_router_add_sink(s, TI_J784S4_INTR_MAIN_GPIO, j,
                     qdev_get_gpio_in(vim, j < 16 ? 396 + j : 176 + j - 16),
                     what, errp);
        }
        for (unsigned j = 16; ok && j < 32; j++) {
            snprintf(what, sizeof(what), "wkup-gpio-intr-out%u-r5-%u", j, c);
            ok = j784s4_router_add_sink(s, TI_J784S4_INTR_WKUP_GPIO, j,
                     qdev_get_gpio_in(vim, 488 + j - 16), what, errp);
        }
    }
    /* MCU R5FSS0 cores 0 and 1 */
    for (unsigned c = 0; ok && c < MIN(s->r5f_num, 2); c++) {
        for (unsigned j = 0; ok && j < 16; j++) {
            snprintf(what, sizeof(what), "wkup-gpio-intr-out%u-r5-%u", j, c);
            ok = j784s4_router_add_sink(s, TI_J784S4_INTR_WKUP_GPIO, j,
                     qdev_get_gpio_in(DEVICE(&s->r5[c].vim), 124 + j),
                     what, errp);
        }
    }
    for (unsigned j = 0; ok && j < 8; j++) {
        snprintf(what, sizeof(what), "main-gpio-intr-out%u-esm0", j);
        ok = j784s4_router_add_sink(s, TI_J784S4_INTR_MAIN_GPIO, j,
                 qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN], 664 + j),
                 what, errp);
    }
    for (unsigned j = 8; ok && j < 16; j++) {
        snprintf(what, sizeof(what), "wkup-gpio-intr-out%u-wkup-esm0", j);
        ok = j784s4_router_add_sink(s, TI_J784S4_INTR_WKUP_GPIO, j,
                 qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP], 120 + j - 8),
                 what, errp);
    }
    return ok;
}

bool ti_j784s4_realize_pads(TIJ784S4State *s, Error **errp)
{
    qemu_irq *lv = qemu_allocate_irqs(j784s4_pad_level, s,
                                      TI_J784S4_GPIO_NUM * TI_K3_GPIO_MAX_PINS);
    qemu_irq *pi = qemu_allocate_irqs(j784s4_pad_pin_irq, s,
                                      TI_J784S4_GPIO_NUM * TI_K3_GPIO_MAX_PINS);
    TIK3GpioState *grp[TI_K3_GPIO_MAX_GROUP];

    for (int k = 1; k <= 6; k++) {
        ti_k3_ctrlmmr_rw_set_modelled(&s->wkup_ctrlmmr, J784S4_DBOUNCE_CFG(k));
    }
    for (int d = 0; d < 2; d++) {
        int n = 0;

        while (n < 4 && j784s4_pad_inst[d][n] >= 0) {
            grp[n] = &s->gpio[j784s4_pad_inst[d][n]];
            n++;
        }
        ti_k3_gpio_share_pads(grp, n, j784s4_pad_ctl, s);
    }
    for (int i = 0; i < TI_J784S4_GPIO_NUM; i++) {
        DeviceState *dev = DEVICE(&s->gpio[i]);
        unsigned pins = s->gpio[i].num_pins;
        unsigned irqs = j784s4_pad_wkup(i) ? J784S4_GPIO_PIN_IRQS_WKUP :
                                             J784S4_GPIO_PIN_IRQS_MAIN;

        ti_k3_gpio_set_debounce_fn(&s->gpio[i], j784s4_pad_debounce_ns, s);
        if (j784s4_pad_wkup(i)) {
            ti_k3_gpio_set_clk_fn(&s->gpio[i], j784s4_wkup_gpio_clk, s);
        }
        for (unsigned n = 0; n < pins; n++) {
            qdev_connect_gpio_out_named(dev, "pad", n,
                                        lv[i * TI_K3_GPIO_MAX_PINS + n]);
            if (n < irqs) {
                qdev_connect_gpio_out_named(dev, "pin-irq", n,
                                            pi[i * TI_K3_GPIO_MAX_PINS + n]);
            }
        }
    }
    return j784s4_gpiomux_outputs(s, errp);
}
