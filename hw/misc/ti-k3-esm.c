/*
 * TI K3 ESM (Error Signaling Module): WKUP_ESM0, MCU_ESM0, ESM0 of J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Register file: TI SDL sdlr_esm.h (esm/v0/v0_0, mcupsdk-core, read as
 *   a reference, nothing copied; SHA-256 b783afa4...): PID 0x00, INFO 0x04,
 *   EN 0x08, SFT_RST 0x0c, ERR_RAW/ERR_STS/ERR_EN_SET/ERR_EN_CLR 0x10-0x1c,
 *   LOW_PRI 0x20, HI_PRI 0x24, LOW 0x28, HI 0x2c, EOI 0x30, PIN_CTRL 0x40
 *   (KEY[3:0], PWM_EN[7:4]), PIN_STS 0x44, PIN_CNTR(_PRE) 0x48/0x4c,
 *   PWMH/PWML_PIN_CNTR(_PRE) 0x50-0x5c; per group of 32 events at
 *   0x400 + 0x20 g: RAW, STS, INTR_EN_SET, INTR_EN_CLR, INT_PRIO,
 *   PIN_EN_SET, PIN_EN_CLR.
 * - Reset values, PID and INFO per instance: TI's J784S4 register
 *   spreadsheet (J784S4_Registers_Public_20250808, sheets ESM0, MCU_ESM0,
 *   WKUP_ESM0): PID 0x6FE04900 / 0x6FE02900 / 0x6FE04900, INFO 0x216 /
 *   0x104 / 0x204 (GROUPS 22 / 4 / 4, PULSE_GROUPS 2 / 1 / 2), LOW_PRI
 *   and HI_PRI reset 0xFFFFFFFF.
 * - Behaviour: TRM SPRUJ52E 12.10.2 (ESM): an event enabled in INTR_EN
 *   raises the low (INT_PRIO 0, default) or high (1) priority interrupt
 *   while its raw status is set; writing 1 to STS_j clears the raw status
 *   (a level event still high sets it again); LOW_PRI/HI_PRI give the
 *   lowest-numbered pending pulse [31:16] and level [15:0] event, 0xFFFF
 *   for none; PIN_CTRL KEY 0x0 normal, 0xA force error (from idle only),
 *   0x5 CLEAR (de-asserts the pin when nothing pin-enabled is pending,
 *   then KEY returns to 0); error pin active low.
 * - What software does: TI U-Boot 11.02.18 drivers/misc/k3_esm.c (SFT_RST
 *   0xF; per pin read-modify-write of INT_PRIO, STS, PIN_EN_SET,
 *   INTR_EN_SET; EN 0xF) and TI SDL sdl_esm.c (SDL_ESM_init reads back the
 *   enables, priorities and pin influence and fails on a mismatch; EN must
 *   read 0xF; SDL_ESM_clrNError expects PIN_STS.VAL 1 after a CLEAR).
 *
 * Inferred, not measured
 * ----------------------
 * - STS_j and ERR_STS read the raw status masked by the interrupt enable
 *   ("Enable Status/Clear"); RAW_j and ERR_RAW are write-1-to-set.
 * - EN KEY 0xF is the master interrupt enable (any other value masks the
 *   three interrupt outputs); the error pin is not masked by it.
 * - SFT_RST KEY 0xF resets every register but PID/INFO and puts the pin
 *   in idle; the field reads 0 afterwards.
 * - The pulse groups are the highest-numbered ones (MCU_ESM0: group 3,
 *   events 96-127, matches the appendix's PLS_EVENT inputs 96-105).
 * - After a POR the pin is idle (PIN_STS.VAL 1); see esm_read() on TRM
 *   Table 12-508. A warm reset (ti_k3_esm_next_reset_warm()) keeps an
 *   asserted pin and sets INFO.LAST_RESET.
 *
 * Limits
 * ------
 * - The integration has level interrupt outputs only (Table 12-506), so
 *   EOI has nothing to re-pulse: accepted, no effect.
 * - The error pin state machine of Figure 12-570 with the minimum time
 *   interval (PIN_CNTR_PRE ESM clocks, property clock-hz; PIN_CNTR counts
 *   down) is modelled. ERR_RAW is only set by software (the
 *   triple flops cannot disagree in the model); its bits and ERR_EN's are
 *   one per group, the rest reserved (sheets 115-117: 21:0 on ESM0, 3:0 on
 *   MCU_ESM0 and WKUP_ESM0).
 *
 * PWM mode (TRM 12.10.2.3.4, 12.10.2.1; not on MCU_ESM0, 5.5.14.1)
 * ---------------------------------------------------------------
 * TI: with no error the pin toggles with the high and low widths set in
 * the MMRs; an error freezes the pin at its level until it is cleared
 * (12.10.2.3.4); the frozen level is held for at least a set time, after
 * which the pin resumes its PWM pattern if a processor has cleared the
 * error (12.10.2.1). Selected by PIN_CTRL PWM_EN 0xF (sheet
 * 115 "PWM enable", bits 7:4; TI SDL SDL_ESM_setPinOutMode() writes
 * SDL_ESM_PWM_PINOUT 0xF there; the TRM's text names ESM_EN[7-4], which
 * the sheet and the SDL do not have).
 * Modelled: in ESM_IDLE the pin is high for PWMH_PIN_CNTR_PRE ESM clocks,
 * then low for PWML_PIN_CNTR_PRE, and so on, in virtual time;
 * PWMH_PIN_CNTR / PWML_PIN_CNTR read the running count of the present
 * phase, the other one 0. In every other state of Figure 12-570 (ESM_ERROR,
 * ESM_WAIT, ESM_FORCE_ERROR) the pin keeps the level it had and the count
 * stops; back in ESM_IDLE (events cleared, CLEAR written, minimum interval
 * over) the pattern goes on where it stopped. PIN_STS VAL and the "nerror"
 * line follow the pin.
 * Inferred (TI gives no more than the two quotes; searched TRM 12.10.2 and
 * 5.5.14, sheets 115-117, the SDL's sdl_esm.c / sdlr_esm.h): the pin holds
 * its present level on an error rather than going low (the "Error Pin
 * (PWM)" traces of Figures 12-571..576 stay high through the error and
 * fall some time after the level pin is released); a phase lasts exactly
 * its pre-load in clocks, at least one; a pre-load written while running
 * is taken at the next load; only PWM_EN 0xF selects PWM; the pattern
 * starts from the pin's level when PWM mode is switched on (ESM_IDLE: a
 * full high phase); in level mode
 * the PWM counters read 0 (the sheet's reset). Limit: with a phase shorter
 * than 1 us the registers still follow the pattern but the "nerror" line
 * is not toggled (it stays high; a 167 MHz line would stall the emulator).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "qapi/visitor.h"
#include "hw/core/sysbus.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-esm.h"
#include "migration/vmstate.h"

#define R_PID               0x00
#define R_INFO              0x04
#define R_EN                0x08
#define R_SFT_RST           0x0c
#define R_ERR_RAW           0x10
#define R_ERR_STS           0x14
#define R_ERR_EN_SET        0x18
#define R_ERR_EN_CLR        0x1c
#define R_LOW_PRI           0x20
#define R_HI_PRI            0x24
#define R_LOW               0x28
#define R_HI                0x2c
#define R_EOI               0x30
#define R_PIN_CTRL          0x40
#define R_PIN_STS           0x44
#define R_PIN_CNTR          0x48
#define R_PIN_CNTR_PRE      0x4c
#define R_PWMH_PIN_CNTR     0x50
#define R_PWMH_PIN_CNTR_PRE 0x54
#define R_PWML_PIN_CNTR     0x58
#define R_PWML_PIN_CNTR_PRE 0x5c
#define R_GRP_BASE          0x400
#define R_GRP_STRIDE        0x20

#define KEY_MASK            0xf
#define EN_KEY_ENABLE       0xf
#define SFT_RST_KEY         0xf
#define PIN_KEY_NORMAL      0x0
#define PIN_KEY_CLEAR       0x5
#define PIN_KEY_FORCE       0xa
#define CNTR_MASK           0x00ffffff
#define PWM_EN_SHIFT        4
#define PWM_EN_PWM          0xf     /* TI SDL SDL_ESM_PWM_PINOUT */
/* Shorter PWM phases are not driven on the "nerror" line. */
#define PWM_MIN_EDGE_NS     1000

/* HW-VERIFY(safety): the pulse-event groups of an ESM are its highest-numbered groups (ESM0: groups 20-21, events 640-703; MCU_ESM0: group 3, events 96-127; WKUP_ESM0: groups 2-3, events 64-127) and every lower group is a level group; TI: ESM_INFO gives only the counts (GROUPS, PULSE_GROUPS); the appendix names each connected input ESM_PLS_EVENT_IN_n or ESM_LVL_EVENT_IN_n, which fits (MCU_ESM0 pulse 96-105, ESM0 pulse 685-703, WKUP_ESM0 level 17), but no text says where the pulse groups sit; check: no direct check from software for unconnected inputs; closest: read ESM_INFO (0x00700004, 0x40800004, 0x42080004: 216h, 104h, 204h in bits 30:0) and confirm that every ESM_PLS_EVENT_IN_n of the appendix has n >= 32 x (GROUPS - PULSE_GROUPS) */
static bool esm_is_pulse_group(TIK3EsmState *s, int g)
{
    return g >= s->groups - s->pulse_groups;
}

static bool esm_pin_pending(TIK3EsmState *s)
{
    for (int g = 0; g < s->groups; g++) {
        if (s->raw[g] & s->pin_en[g]) {
            return true;
        }
    }
    return false;
}

/* LOW_PRI / HI_PRI: lowest pending pulse [31:16] and level [15:0] event */
static uint32_t esm_prioritized(TIK3EsmState *s, bool hi)
{
    uint32_t pls = 0xffff, lvl = 0xffff;

    for (int g = 0; g < s->groups; g++) {
        uint32_t p = s->raw[g] & s->intr_en[g] & (hi ? s->prio[g] : ~s->prio[g]);

        if (!p) {
            continue;
        }
        if (esm_is_pulse_group(s, g)) {
            if (pls == 0xffff) {
                pls = g * 32 + ctz32(p);
            }
        } else if (lvl == 0xffff) {
            lvl = g * 32 + ctz32(p);
        }
    }
    return (pls << 16) | lvl;
}

/* LOW / HI: one bit per group with a pending interrupt of that priority */
static uint32_t esm_group_status(TIK3EsmState *s, bool hi)
{
    uint32_t v = 0;

    for (int g = 0; g < s->groups; g++) {
        if (s->raw[g] & s->intr_en[g] & (hi ? s->prio[g] : ~s->prio[g])) {
            v |= 1u << g;
        }
    }
    return v;
}

static int64_t esm_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

/*
 * The error pin state machine of TRM Figure 12-570: a pending
 * pin-enabled event asserts the pin and starts the minimum time interval
 * (PIN_CNTR_PRE ESM clocks); a CLEAR with nothing pending leaves ESM_ERROR,
 * for ESM_IDLE once the interval is over, else for ESM_WAIT until it is;
 * a new pending event in ESM_WAIT goes back to ESM_ERROR without
 * restarting the interval.
 */
static void esm_pin_eval(TIK3EsmState *s, bool clear)
{
    bool pend = esm_pin_pending(s);
    int64_t now = esm_now();

    switch (s->pin_state) {
    case TI_K3_ESM_PIN_IDLE:
        if (pend) {
            s->interval_end = now + muldiv64(s->pin_cntr_pre,
                                             NANOSECONDS_PER_SECOND,
                                             s->clock_hz);
            s->pin_state = TI_K3_ESM_PIN_ERROR;
            if (s->interval_end > now) {
                timer_mod(s->interval, s->interval_end);
            }
        }
        break;
    case TI_K3_ESM_PIN_ERROR:
        if (clear && !pend) {
            s->pin_state = now >= s->interval_end ? TI_K3_ESM_PIN_IDLE
                                                  : TI_K3_ESM_PIN_WAIT;
        }
        break;
    case TI_K3_ESM_PIN_WAIT:
        if (pend) {
            s->pin_state = TI_K3_ESM_PIN_ERROR;
        } else if (now >= s->interval_end) {
            s->pin_state = TI_K3_ESM_PIN_IDLE;
        }
        break;
    default:
        break;
    }
}

/* PIN_CNTR: the minimum interval counter, counting down while it runs */
static uint32_t esm_pin_cntr(TIK3EsmState *s)
{
    int64_t left = s->interval_end - esm_now();

    if (s->pin_state == TI_K3_ESM_PIN_IDLE || left <= 0) {
        return 0;
    }
    return MIN(muldiv64(left, s->clock_hz, NANOSECONDS_PER_SECOND),
               CNTR_MASK);
}

/* One bit per group: ERR_RAW, ERR_STS, ERR_EN (sheets 115-117) */
static uint32_t esm_groups_mask(TIK3EsmState *s)
{
    return s->groups >= 32 ? UINT32_MAX : (1u << s->groups) - 1;
}

static bool esm_pwm_mode(TIK3EsmState *s)
{
    return s->pwm && ((s->pin_ctrl >> PWM_EN_SHIFT) & 0xf) == PWM_EN_PWM;
}

/* Length in ESM clocks of a PWM phase with this level: at least one. */
static uint32_t esm_pwm_len(TIK3EsmState *s, bool level)
{
    return MAX(level ? s->pwmh_cntr_pre : s->pwml_cntr_pre, 1);
}

/* ESM clocks of the running PWM phase that have passed. */
static uint64_t esm_pwm_elapsed(TIK3EsmState *s)
{
    return muldiv64(esm_now() - s->pwm_anchor, s->clock_hz,
                    NANOSECONDS_PER_SECOND) - s->pwm_base;
}

/*
 * Bring the PWM pattern up to now: the phases that ended since the last
 * call each loaded the pre-load of their level (call before a pre-load
 * changes).
 */
static void esm_pwm_sync(TIK3EsmState *s)
{
    uint64_t e, first, period;

    if (!s->pwm_on) {
        return;
    }
    e = esm_pwm_elapsed(s);
    if (e < s->pwm_cur) {
        return;
    }
    e -= s->pwm_cur;
    s->pwm_base += s->pwm_cur;
    first = esm_pwm_len(s, !s->pwm_level);
    period = first + esm_pwm_len(s, s->pwm_level);
    s->pwm_base += e / period * period;
    if (e % period < first) {
        s->pwm_level = !s->pwm_level;
    } else {
        s->pwm_base += first;
    }
    s->pwm_cur = esm_pwm_len(s, s->pwm_level);
}

/* The count of the PWM high (level true) or low counter */
static uint32_t esm_pwm_cntr(TIK3EsmState *s, bool level)
{
    esm_pwm_sync(s);
    if (!esm_pwm_mode(s) || s->pwm_level != level) {
        return 0;
    }
    return s->pwm_on ? s->pwm_cur - esm_pwm_elapsed(s) : s->pwm_cur;
}

/*
 * Follow the mode and the pin state machine: the pattern runs in ESM_IDLE
 * and holds (level and count) in every other state; level mode resets it.
 */
/*
 * HW-VERIFY(safety): on an error the PWM pin holds the level it has (not
 * low), the pre-loads are taken at the next phase, and the PWM counters
 * read 0 in level mode; TI: 12.10.2.3.4: the pin stops toggling and
 * holds its level until the error is cleared, Figures 12-571..576; check:
 * WKUP_ESM0 0x42080000 PWMH_PRE (0x54) / PWML_PRE (0x5C) large, PIN_CTRL
 * (0x40) F0h, force an enabled pin event (RAW 0x400) in the high and in the
 * low phase, read PIN_STS (0x44) each time
 */
static void esm_pwm_update(TIK3EsmState *s)
{
    bool mode = esm_pwm_mode(s);
    bool run = mode && s->pin_state == TI_K3_ESM_PIN_IDLE;

    esm_pwm_sync(s);
    if (run && !s->pwm_on) {
        if (!s->pwm_cur) {
            s->pwm_cur = esm_pwm_len(s, s->pwm_level);
        }
        s->pwm_anchor = esm_now();
        s->pwm_base = 0;
        s->pwm_on = true;
    } else if (!run && s->pwm_on) {
        s->pwm_cur -= esm_pwm_elapsed(s);
        s->pwm_on = false;
    }
    if (!mode) {
        /* the next PWM mode starts with a full high phase */
        s->pwm_level = true;
        s->pwm_cur = 0;
    }
    if (s->pwm_on) {
        uint32_t shortest = MIN(esm_pwm_len(s, true), esm_pwm_len(s, false));

        if (muldiv64(shortest, NANOSECONDS_PER_SECOND, s->clock_hz) <
            PWM_MIN_EDGE_NS) {
            if (!s->pwm_fast_logged) {
                s->pwm_fast_logged = true;
                qemu_log_mask(LOG_UNIMP, "%s: PWM phases under %d ns: the "
                              "error pin line is not toggled\n",
                              object_get_canonical_path_component(OBJECT(s)),
                              PWM_MIN_EDGE_NS);
            }
            timer_del(s->pwm_timer);
        } else {
            timer_mod(s->pwm_timer, s->pwm_anchor +
                      muldiv64_round_up(s->pwm_base + s->pwm_cur,
                                        NANOSECONDS_PER_SECOND, s->clock_hz));
        }
    } else {
        timer_del(s->pwm_timer);
    }
}

/* The level of error_pin_n: 1 high (level mode: no error) */
static bool esm_pin_level(TIK3EsmState *s)
{
    if (esm_pwm_mode(s)) {
        esm_pwm_sync(s);
        return s->pwm_level;
    }
    return s->pin_state == TI_K3_ESM_PIN_IDLE;
}

/* The level driven on "nerror": as the pin, but see PWM_MIN_EDGE_NS. */
static bool esm_line_level(TIK3EsmState *s)
{
    if (s->pwm_on && !timer_pending(s->pwm_timer)) {
        return true;
    }
    return esm_pin_level(s);
}

static void esm_update(TIK3EsmState *s)
{
    /* HW-VERIFY(safety): ESM_EN KEY (bits 3:0) = Fh enables the three interrupt outputs (configuration, high, low) and any other value masks them, while the error pin is not gated by it: a pin-enabled event asserts the pin with ESM_EN = 0; TI: sheets 115-117 "Global Enable" and the TRM's ESM initialisation sequence step 8 ("Enable the global interrupts by setting ESM_EN Register bits [3:0] to 0Fh") name the interrupts; whether the pin is gated too is not said; check: MCU_ESM0 from U-Boot (its pin is only WKUP_ESM0 event 63: stop the chain there first with mw.l 0x42080438 80000000): mw.l 0x40800008 0; mw.l 0x40800414 1; mw.l 0x40800400 1; md.l 0x40800044 1: VAL (bit 0) = 0, pin asserted, with ESM_EN = 0 means the model is right; undo with mw.l 0x40800404 1; mw.l 0x40800418 1; mw.l 0x40800040 5; mw.l 0x40800008 f; mw.l 0x42080434 80000000 */
    bool on = (s->en & KEY_MASK) == EN_KEY_ENABLE;

    esm_pin_eval(s, false);
    esm_pwm_update(s);
    qemu_set_irq(s->irq[TI_K3_ESM_IRQ_CFG], on && (s->err_raw & s->err_en));
    qemu_set_irq(s->irq[TI_K3_ESM_IRQ_HI], on && esm_group_status(s, true));
    qemu_set_irq(s->irq[TI_K3_ESM_IRQ_LOW], on && esm_group_status(s, false));
    qemu_set_irq(s->nerror, esm_line_level(s));
}

/* HW-VERIFY(safety): ESM_SFT_RST KEY = Fh resets every register except PID and INFO (not only the raw status and the enables: also ESM_EN, the priorities, PIN_CTRL, PIN_CNTR_PRE and the PWM pre-loads), a level event still asserted is latched again at once, and SFT_RST reads 0; TI: sheets 115-117: the register clears the raw status and the enables globally; TRM 12.10.2.3.3: a global soft reset moves the error pin to ESM_IDLE at once; the other registers are not named; check: MCU_ESM0 from U-Boot: mw.l 0x40800410 1; mw.l 0x4080004c 100; mw.l 0x4080000c f; then INT_PRIO_0 (0x40800410) = 0, PIN_CNTR_PRE (0x4080004C) = 0, SFT_RST (0x4080000C) = 0 and PID (0x40800000) = 6FE02900 mean the model is right; side effect: the R5 SPL's MCU_ESM0 set-up (event 95) is gone until the next boot */
static void esm_soft_reset(TIK3EsmState *s)
{
    s->en = 0;
    s->err_raw = 0;
    s->err_en = 0;
    s->pin_ctrl = 0;
    s->pin_cntr_pre = 0;
    s->pwmh_cntr_pre = 0;
    s->pwml_cntr_pre = 0;
    memset(s->intr_en, 0, sizeof(s->intr_en));
    memset(s->prio, 0, sizeof(s->prio));
    memset(s->pin_en, 0, sizeof(s->pin_en));
    /* A level input still high is captured again. */
    for (int g = 0; g < TI_K3_ESM_MAX_GROUPS; g++) {
        s->raw[g] = esm_is_pulse_group(s, g) ? 0 : s->level[g];
    }
    /* "a Global Soft Reset will immediately transition ... ESM_IDLE" */
    s->pin_state = TI_K3_ESM_PIN_IDLE;
    s->interval_end = 0;
    timer_del(s->interval);
    /* PIN_CTRL is 0: level mode */
    s->pwm_on = false;
    s->pwm_level = true;
    s->pwm_cur = 0;
    timer_del(s->pwm_timer);
}

static uint64_t esm_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3EsmState *s = opaque;

    if (addr >= R_GRP_BASE) {
        int g = (addr - R_GRP_BASE) / R_GRP_STRIDE;

        if (g >= s->groups) {
            goto bad;
        }
        switch ((addr - R_GRP_BASE) % R_GRP_STRIDE) {
        case 0x00: return s->raw[g];
        /* HW-VERIFY(safety): ESM_STS_j (400h + 20h j + 4) and ESM_ERR_STS read the raw status masked by the interrupt enable: an event that is raw but not interrupt-enabled reads 1 in ESM_RAW_j and 0 in ESM_STS_j; TI: sheets 115-117 call the fields "Enable Status/Clear" and say no more; the TRM's 12.10.2.3.1 names the enable registers, not what STS reads for a disabled event; check: MCU_ESM0 (0x40800000) from U-Boot, event 0 with INTR_EN (0x40800408 bit 0) and PIN_EN (0x40800414 bit 0) reading 0: mw.l 0x40800400 1; md.l 0x40800400 2: RAW bit 0 = 1 and STS (0x40800404) bit 0 = 0 means the model is right; clean up with mw.l 0x40800404 1 */
        case 0x04: return s->raw[g] & s->intr_en[g];
        case 0x08: case 0x0c: return s->intr_en[g];
        case 0x10: return s->prio[g];
        case 0x14: case 0x18: return s->pin_en[g];
        default: goto bad;
        }
    }
    switch (addr) {
    case R_PID: return s->pid;
    case R_INFO:
        return (uint32_t)s->last_warm << 31 | (s->pulse_groups << 8) |
               s->groups;
    case R_EN: return s->en;
    case R_SFT_RST: return 0;
    case R_ERR_RAW: return s->err_raw;
    case R_ERR_STS: return s->err_raw & s->err_en;
    case R_ERR_EN_SET: case R_ERR_EN_CLR: return s->err_en;
    case R_LOW_PRI: return esm_prioritized(s, false);
    case R_HI_PRI: return esm_prioritized(s, true);
    case R_LOW: return esm_group_status(s, false);
    case R_HI: return esm_group_status(s, true);
    case R_EOI: return 0;
    case R_PIN_CTRL: return s->pin_ctrl;
    /* HW-VERIFY(safety): ESM_PIN_STS VAL (bit 0) is the level of the error pin: 1 with the pin high (no error), so 1 after a power-on reset has been released and after a CLEAR, 0 while the pin is asserted low; TI: sheets 115-117 "Value of the error_pin_n" (reset 0) and TI SDL SDL_ESM_clrNError() (expects 1 after a CLEAR) against TRM Table 12-508, whose VAL column gives 0 with the pin high after POR and 1 with it low after a warm reset; check: in U-Boot with no error pending: md.l 0x42080044 1; md.l 0x40800044 1; md.l 0x00700044 1: bit 0 = 1 on each means the model is right */
    case R_PIN_STS:
        /*
         * VAL = the level of error_pin_n, 1 high (no error): the sheet's
         * field text "Value of the error_pin_n" and TI SDL
         * (SDL_ESM_clrNError() fails unless VAL reads 1 after a CLEAR).
         * TRM Table 12-508 disagrees and with itself: VAL 0 with the pin
         * high after POR, 1 with it low after a warm reset, 0 with it low
         * when forced; no one reading of VAL fits its rows, so the field
         * text and TI's own driver win. The sheet's reset 0 is the pin
         * during POR (asserted).
         */
        return esm_pin_level(s);
    case R_PIN_CNTR: return esm_pin_cntr(s);
    case R_PIN_CNTR_PRE: return s->pin_cntr_pre;
    }
    if (s->pwm) {
        switch (addr) {
        case R_PWMH_PIN_CNTR: return esm_pwm_cntr(s, true);
        case R_PWML_PIN_CNTR: return esm_pwm_cntr(s, false);
        case R_PWMH_PIN_CNTR_PRE: return s->pwmh_cntr_pre;
        case R_PWML_PIN_CNTR_PRE: return s->pwml_cntr_pre;
        }
    }
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad read offset 0x%" HWADDR_PRIx "\n",
                  object_get_canonical_path_component(OBJECT(s)), addr);
    return 0;
}

static void esm_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3EsmState *s = opaque;
    uint32_t v = val;

    if (addr >= R_GRP_BASE) {
        int g = (addr - R_GRP_BASE) / R_GRP_STRIDE;

        if (g >= s->groups) {
            goto bad;
        }
        switch ((addr - R_GRP_BASE) % R_GRP_STRIDE) {
        case 0x00: s->raw[g] |= v; break;
        case 0x04:
            /*
             * W1C. A level event still asserted is captured again; so is
             * a pulse input that stays high ("treated as a new pulse event
             * when it is cleared", TRM 12.10.2.3.1.2.2 c).
             */
            s->raw[g] &= ~v;
            s->raw[g] |= s->level[g];
            if (v && s->clear_notify) {
                esm_update(s);
                s->clear_notify(s->clear_opaque);
                return;
            }
            break;
        case 0x08: s->intr_en[g] |= v; break;
        case 0x0c: s->intr_en[g] &= ~v; break;
        case 0x10: s->prio[g] = v; break;
        case 0x14: s->pin_en[g] |= v; break;
        case 0x18: s->pin_en[g] &= ~v; break;
        default: goto bad;
        }
        esm_update(s);
        return;
    }
    switch (addr) {
    case R_EN: s->en = v & KEY_MASK; break;
    case R_SFT_RST:
        if ((v & KEY_MASK) == SFT_RST_KEY) {
            esm_soft_reset(s);
            if (s->clear_notify) {
                esm_update(s);
                s->clear_notify(s->clear_opaque);
                return;
            }
        }
        break;
    case R_ERR_RAW: s->err_raw |= v & esm_groups_mask(s); break;
    case R_ERR_STS: s->err_raw &= ~v; break;
    case R_ERR_EN_SET: s->err_en |= v & esm_groups_mask(s); break;
    case R_ERR_EN_CLR: s->err_en &= ~v; break;
    case R_EOI: break;
    /* HW-VERIFY(safety): PWM_EN is ESM_PIN_CTRL bits 7:4 (ESM0 and WKUP_ESM0; reserved on MCU_ESM0) and ESM_EN has only its KEY in bits 3:0; TI: sheets 115 and 117 (PIN_CTRL PWM_EN 7:4) and TI SDL SDL_ESM_setPinOutMode() against TRM 12.10.2.3.3, whose text reads "the ESM_EN[7-4] PWM_EN field"; check: ESM0 from U-Boot with the PMIC's ESM_SOC not started (PWM mode toggles SOC_SAFETY_ERRORn): mw.l 0x00700008 ff; md.l 0x00700008 1 reads 0000000F, and mw.l 0x00700040 f0; md.l 0x00700040 1 reads 000000F0: the model is right; restore with mw.l 0x00700040 0 */
    case R_PIN_CTRL:
        if (!s->pwm) {
            v &= KEY_MASK;          /* MCU_ESM0: 31:4 reserved (sheet) */
        }
        esm_pwm_sync(s);
        if (!esm_pwm_mode(s) && ((v >> PWM_EN_SHIFT) & 0xf) == PWM_EN_PWM) {
            /* PWM mode begins from the pin's present level */
            s->pwm_level = s->pin_state == TI_K3_ESM_PIN_IDLE;
            s->pwm_cur = 0;
        }
        switch (v & KEY_MASK) {
        case PIN_KEY_FORCE:
            /* force error mode only from idle (TRM Table 12-509) */
            if (s->pin_state == TI_K3_ESM_PIN_IDLE) {
                s->pin_state = TI_K3_ESM_PIN_FORCE;
            }
            s->pin_ctrl = v & 0xff;
            break;
        case PIN_KEY_CLEAR:
            if (s->pin_state == TI_K3_ESM_PIN_FORCE) {
                s->pin_state = TI_K3_ESM_PIN_IDLE;
            }
            esm_pin_eval(s, true);
            /* KEY returns to normal mode on the next cycle */
            s->pin_ctrl = v & 0xf0;
            break;
        default:
            /* normal mode (0 or any other value) ends force error mode */
            if (s->pin_state == TI_K3_ESM_PIN_FORCE) {
                s->pin_state = TI_K3_ESM_PIN_IDLE;
            }
            s->pin_ctrl = v & 0xff;
            break;
        }
        break;
    case R_PIN_CNTR_PRE: s->pin_cntr_pre = v & CNTR_MASK; break;
    case R_PWMH_PIN_CNTR_PRE:
        if (!s->pwm) {
            goto bad;
        }
        esm_pwm_sync(s);    /* taken at the next load */
        s->pwmh_cntr_pre = v & CNTR_MASK;
        break;
    case R_PWML_PIN_CNTR_PRE:
        if (!s->pwm) {
            goto bad;
        }
        esm_pwm_sync(s);
        s->pwml_cntr_pre = v & CNTR_MASK;
        break;
    case R_PWMH_PIN_CNTR: case R_PWML_PIN_CNTR:
        if (!s->pwm) {
            goto bad;
        }
        break;  /* read-only */
    case R_PID: case R_INFO: case R_LOW_PRI: case R_HI_PRI: case R_LOW:
    case R_HI: case R_PIN_STS: case R_PIN_CNTR:
        break;  /* read-only */
    default:
        goto bad;
    }
    esm_update(s);
    return;
bad:
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad write offset 0x%" HWADDR_PRIx
                  " value 0x%" PRIx32 "\n",
                  object_get_canonical_path_component(OBJECT(s)), addr, v);
}

static const MemoryRegionOps esm_ops = {
    .read = esm_read,
    .write = esm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* Error event input n: level groups follow the line, pulse groups latch a rising edge. */
static void esm_set_event(void *opaque, int n, int level)
{
    TIK3EsmState *s = opaque;
    int g = n / 32;
    uint32_t bit = 1u << (n % 32);
    bool was = s->level[g] & bit;

    if (level) {
        s->level[g] |= bit;
        if (!esm_is_pulse_group(s, g) || !was) {
            s->raw[g] |= bit;
        }
    } else {
        s->level[g] &= ~bit;
    }
    esm_update(s);
}

void ti_k3_esm_set_clear_notify(TIK3EsmState *s, TIK3EsmClearNotify fn,
                                void *opaque)
{
    s->clear_notify = fn;
    s->clear_opaque = opaque;
}

/*
 * Raise event n as a pulse (its line goes high, then low): a pulse group
 * latches it, a level group keeps the raw status until software clears
 * it. Used by "inject-event" (QMP qom-set) and by event sources that are
 * pulses (the RTI watchdogs). Returns true when the error pin is asserted
 * afterwards (ERR_O low), i.e. the event is routed to the pin.
 */
bool ti_k3_esm_pulse_event(TIK3EsmState *s, unsigned n)
{
    int g = n / 32;
    uint32_t bit = 1u << (n % 32);

    if (n >= s->groups * 32u) {
        return false;
    }
    s->raw[g] |= bit;
    esm_update(s);
    return s->pin_state != TI_K3_ESM_PIN_IDLE;
}

static void esm_set_inject_event(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    TIK3EsmState *s = TI_K3_ESM(obj);
    uint32_t n;

    if (!visit_type_uint32(v, name, &n, errp)) {
        return;
    }
    if (n >= s->groups * 32u) {
        error_setg(errp, "ti-k3-esm: event %u out of range (0..%u)", n,
                   s->groups * 32u - 1);
        return;
    }
    ti_k3_esm_pulse_event(s, n);
}

void ti_k3_esm_next_reset_warm(TIK3EsmState *s)
{
    s->warm_next = true;
}

/* the next reset is a power-on after all (MCU_PORz): ESM_POR_RST */
void ti_k3_esm_next_reset_cold(TIK3EsmState *s)
{
    s->warm_next = false;
}

/*
 * A POR resets everything, the pin to ESM_IDLE once POR is released
 * (Table 12-508); a warm reset (ESM_RST) resets the registers but not the
 * error pin logic ("the error pin logic is only reset by a POR", TRM
 * 12.10.2.3.3): an asserted pin stays asserted until a CLEAR, KEY reads
 * normal (Table 12-508), so a forced pin is released. INFO.LAST_RESET
 * says which it was: 0 POR, 1 warm reset (TI MCU+ SDK esmInfo_t
 * lastRstType, the same ESM v0 register; the J784S4 sheets only say
 * it gives the source of the last reset).
 */
/* HW-VERIFY(safety): ESM_INFO LAST_RESET (bit 31) reads 0 after a power-on reset and 1 after a warm reset; TI: sheets 115-117 say only that the field gives the source of the last reset; the two values are from TI's MCU+ SDK API guide for the AM62Ax ESM (esmInfo_t lastRstType: 0 power-on, 1 warm), the same ESM v0; check: md.l 0x42080004 1 after a cold power-up (expect 00000204) and again after a warm reset (U-Boot "reset", a TISCI SYS_RESET, or SW_MCU_WARMRST): 80000204 means the model is right */
static void esm_reset_hold(Object *obj, ResetType type)
{
    TIK3EsmState *s = TI_K3_ESM(obj);
    uint32_t pin = s->pin_state;
    int64_t end = s->interval_end;
    bool warm = s->warm_next;

    s->warm_next = false;
    s->last_warm = warm;
    memset(s->level, 0, sizeof(s->level));
    memset(s->raw, 0, sizeof(s->raw));
    esm_soft_reset(s);
    if (warm && pin != TI_K3_ESM_PIN_IDLE && pin != TI_K3_ESM_PIN_FORCE) {
        s->pin_state = pin;
        s->interval_end = end;
        if (end > esm_now()) {
            timer_mod(s->interval, end);
        }
    }
}

static void esm_reset_exit(Object *obj, ResetType type)
{
    esm_update(TI_K3_ESM(obj));
}

static void esm_interval_cb(void *opaque)
{
    esm_update(opaque);
}

static void esm_realize(DeviceState *dev, Error **errp)
{
    TIK3EsmState *s = TI_K3_ESM(dev);

    if (!s->groups || s->groups > TI_K3_ESM_MAX_GROUPS ||
        s->pulse_groups > s->groups) {
        error_setg(errp, "ti-k3-esm: bad groups %u / pulse-groups %u",
                   s->groups, s->pulse_groups);
        return;
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &esm_ops, s, TYPE_TI_K3_ESM,
                          TI_K3_ESM_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    for (int i = 0; i < TI_K3_ESM_IRQ_NUM; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq[i]);
    }
    if (!s->clock_hz) {
        error_setg(errp, "ti-k3-esm: clock-hz must not be 0");
        return;
    }
    s->interval = timer_new_ns(QEMU_CLOCK_VIRTUAL, esm_interval_cb, s);
    s->pwm_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, esm_interval_cb, s);
    qdev_init_gpio_in(dev, esm_set_event, s->groups * 32);
    qdev_init_gpio_out_named(dev, &s->nerror, TI_K3_ESM_NERROR, 1);
}

static bool esm_warm_needed(void *opaque)
{
    return TI_K3_ESM(opaque)->warm_next;
}

/* a warm reset requested and not yet done: ESM_RST, not ESM_POR_RST */
static const VMStateDescription vmstate_ti_k3_esm_warm = {
    .name = TYPE_TI_K3_ESM "/warm-next",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = esm_warm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(warm_next, TIK3EsmState),
        VMSTATE_END_OF_LIST()
    },
};

static int esm_pre_load(void *opaque)
{
    TI_K3_ESM(opaque)->warm_next = false;   /* no warm-next: none pending */
    return 0;
}

static const VMStateDescription vmstate_ti_k3_esm = {
    .name = TYPE_TI_K3_ESM,
    .version_id = 3,
    .minimum_version_id = 2,
    .pre_load = esm_pre_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(en, TIK3EsmState),
        VMSTATE_UINT32(err_raw, TIK3EsmState),
        VMSTATE_UINT32(err_en, TIK3EsmState),
        VMSTATE_UINT32(pin_ctrl, TIK3EsmState),
        VMSTATE_UINT32(pin_cntr_pre, TIK3EsmState),
        VMSTATE_UINT32(pwmh_cntr_pre, TIK3EsmState),
        VMSTATE_UINT32(pwml_cntr_pre, TIK3EsmState),
        VMSTATE_UINT32_ARRAY(raw, TIK3EsmState, TI_K3_ESM_MAX_GROUPS),
        VMSTATE_UINT32_ARRAY(intr_en, TIK3EsmState, TI_K3_ESM_MAX_GROUPS),
        VMSTATE_UINT32_ARRAY(prio, TIK3EsmState, TI_K3_ESM_MAX_GROUPS),
        VMSTATE_UINT32_ARRAY(pin_en, TIK3EsmState, TI_K3_ESM_MAX_GROUPS),
        VMSTATE_UINT32_ARRAY(level, TIK3EsmState, TI_K3_ESM_MAX_GROUPS),
        VMSTATE_UINT32(pin_state, TIK3EsmState),
        VMSTATE_INT64(interval_end, TIK3EsmState),
        VMSTATE_TIMER_PTR(interval, TIK3EsmState),
        VMSTATE_BOOL(last_warm, TIK3EsmState),
        VMSTATE_BOOL_V(pwm_on, TIK3EsmState, 3),
        VMSTATE_BOOL_V(pwm_level, TIK3EsmState, 3),
        VMSTATE_UINT32_V(pwm_cur, TIK3EsmState, 3),
        VMSTATE_UINT64_V(pwm_base, TIK3EsmState, 3),
        VMSTATE_INT64_V(pwm_anchor, TIK3EsmState, 3),
        VMSTATE_TIMER_PTR_V(pwm_timer, TIK3EsmState, 3),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_esm_warm,
        NULL
    },
};

static const Property ti_k3_esm_properties[] = {
    DEFINE_PROP_UINT32("pid", TIK3EsmState, pid, 0x6fe04900),
    DEFINE_PROP_UINT8("groups", TIK3EsmState, groups, 4),
    DEFINE_PROP_UINT8("pulse-groups", TIK3EsmState, pulse_groups, 1),
    DEFINE_PROP_BOOL("pwm", TIK3EsmState, pwm, true),
    /* WKUP_ESM0/MCU_ESM0: MCU_SYSCLK0 / 6; ESM0: MAIN_SYSCLK0 / 4 = 125 MHz */
    DEFINE_PROP_UINT32("clock-hz", TIK3EsmState, clock_hz, 166666667),
};

static void ti_k3_esm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = esm_realize;
    dc->vmsd = &vmstate_ti_k3_esm;
    dc->desc = "TI K3 Error Signaling Module";
    device_class_set_props(dc, ti_k3_esm_properties);
    rc->phases.hold = esm_reset_hold;
    rc->phases.exit = esm_reset_exit;
    /*
     * Error injection: qom-set <esm> inject-event <n> raises event n as
     * a pulse (e.g. QMP qom-set /machine/soc/esm0 inject-event 688).
     */
    object_class_property_add(oc, "inject-event", "uint32", NULL, NULL,
                              esm_set_inject_event, NULL, NULL);
    object_class_property_set_description(oc, "inject-event",
        "Write an event number to raise that ESM event (error injection)");
}

static const TypeInfo ti_k3_esm_info = {
    .name = TYPE_TI_K3_ESM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3EsmState),
    .class_init = ti_k3_esm_class_init,
};

static void ti_k3_esm_register_types(void)
{
    type_register_static(&ti_k3_esm_info);
}

type_init(ti_k3_esm_register_types)
