/*
 * TI K3 ESM (Error Signaling Module), as on the J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_ESM_H
#define HW_MISC_TI_K3_ESM_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_ESM "ti-k3-esm"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3EsmState, TI_K3_ESM)

#define TI_K3_ESM_MAX_GROUPS 32
#define TI_K3_ESM_MMIO_SIZE  0x1000

/* sysbus IRQs, in this order */
enum {
    TI_K3_ESM_IRQ_CFG,
    TI_K3_ESM_IRQ_HI,
    TI_K3_ESM_IRQ_LOW,
    TI_K3_ESM_IRQ_NUM,
};

/* Named GPIO out: the error pin's level, 1 = inactive (high) */
#define TI_K3_ESM_NERROR "nerror"

/* Called after software cleared raw status bits (see below) */
typedef void (*TIK3EsmClearNotify)(void *opaque);

struct TIK3EsmState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[TI_K3_ESM_IRQ_NUM];
    qemu_irq nerror;

    /* properties */
    uint32_t pid;
    uint8_t groups;
    uint8_t pulse_groups;
    bool pwm;               /* PWM registers and PIN_CTRL PWM_EN exist */
    uint32_t clock_hz;      /* ESM_FICLK (TRM 5.4.3) */

    /* registers */
    uint32_t en;
    uint32_t err_raw;
    uint32_t err_en;
    uint32_t pin_ctrl;
    uint32_t pin_cntr_pre;
    uint32_t pwmh_cntr_pre;
    uint32_t pwml_cntr_pre;
    uint32_t raw[TI_K3_ESM_MAX_GROUPS];
    uint32_t intr_en[TI_K3_ESM_MAX_GROUPS];
    uint32_t prio[TI_K3_ESM_MAX_GROUPS];
    uint32_t pin_en[TI_K3_ESM_MAX_GROUPS];
    /* input levels (level and pulse groups alike) */
    uint32_t level[TI_K3_ESM_MAX_GROUPS];
    /* error pin state machine (TRM Figure 12-570), TI_K3_ESM_PIN_* */
    uint32_t pin_state;
    int64_t interval_end;   /* end of the minimum time interval, ns */
    QEMUTimer *interval;
    /*
     * PWM mode (PIN_CTRL PWM_EN 0xF, TRM 12.10.2.3.4). While pwm_on the
     * pin toggles: the phase with level pwm_level began pwm_base ESM
     * clocks after pwm_anchor and lasts pwm_cur clocks. While not (an
     * error holds the pin) pwm_level is the held level and pwm_cur the
     * held count.
     */
    bool pwm_on;
    bool pwm_level;
    uint32_t pwm_cur;
    uint64_t pwm_base;
    int64_t pwm_anchor;
    QEMUTimer *pwm_timer;   /* the next edge, for the "nerror" line */
    bool pwm_fast_logged;   /* not migrated */
    /* INFO.LAST_RESET: 1 after a warm reset (ESM_RST), 0 after a POR */
    bool last_warm;
    bool warm_next;         /* the next reset is a warm one */
    /* set by the SoC (not migrated) */
    TIK3EsmClearNotify clear_notify;
    void *clear_opaque;
};

enum {
    TI_K3_ESM_PIN_IDLE,     /* pin high */
    TI_K3_ESM_PIN_ERROR,    /* pin low, waiting for a CLEAR */
    TI_K3_ESM_PIN_WAIT,     /* pin low, cleared, minimum interval running */
    TI_K3_ESM_PIN_FORCE,    /* pin low, KEY 0xA */
};

/*
 * The next reset of this ESM is a warm reset (ESM_RST, not ESM_POR_RST):
 * INFO.LAST_RESET reads 1 afterwards and the error pin keeps its state
 * (TRM SPRUJ52E 12.10.2.3.3). Taken by the next reset.
 */
void ti_k3_esm_next_reset_warm(TIK3EsmState *s);
/*
 * The next reset of this ESM is a power-on reset (ESM_POR_RST) after all:
 * a power-on requested while a warm reset is pending undoes
 * ti_k3_esm_next_reset_warm().
 */
void ti_k3_esm_next_reset_cold(TIK3EsmState *s);

/* Pulse event n; true if the error pin is asserted afterwards. */
bool ti_k3_esm_pulse_event(TIK3EsmState *s, unsigned n);

/*
 * @fn runs after software clears raw status (a 1 written to a group's
 * ESM_STS_j, or ESM_SFT_RST): a source that re-sends a pulse event at
 * each update while its fault lasts (the POK PRGs) and stops its clock
 * while nothing can change resumes its updates. NULL: none.
 */
void ti_k3_esm_set_clear_notify(TIK3EsmState *s, TIK3EsmClearNotify fn,
                                void *opaque);

#endif
