/*
 * TI K3 PLL block (PLLFRACF2_SSMOD_16FFT, "PLL_CFG" in the J784S4 TRM)
 *
 * See hw/misc/ti-k3-pll.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_PLL_H
#define HW_MISC_TI_K3_PLL_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_PLL "ti-k3-pll"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PllState, TI_K3_PLL)

/* One PLL per 4 KiB; MAIN PLL_CFG holds PLL0-28 (0x00680000-0x0069cfff). */
#define TI_K3_PLL_MAX           32
#define TI_K3_PLL_STRIDE        0x1000
/* Registers 0x00-0xbc (PID .. HSDIV_CTRL15). */
#define TI_K3_PLL_NREGS         (0xc0 / 4)

typedef struct TIK3Pll {
    uint32_t regs[TI_K3_PLL_NREGS];
    bool kick0_ok;          /* KICK0 written with its key, KICK1 next */
    bool unlocked;
    int64_t lock_at;        /* virtual ns: STAT.LOCK from then, if PLL_EN */
    int64_t ss_t0;          /* virtual ns the SSMOD last started: phase 0 */
} TIK3Pll;

struct TIK3PllState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    TIK3Pll pll[TI_K3_PLL_MAX];

    /* Property "cfg": one CFG value per 4 KiB slot (0: no PLL there). */
    uint32_t num_cfg;
    uint32_t *cfg;
    /*
     * Properties "init-offsets" and "init-values": registers whose value
     * after reset is not the TRM's (slot * 4 KiB + offset; the J784S4 sets
     * the PLLs TI's firmware programs to its defaults).
     */
    uint32_t num_init_offsets;
    uint32_t *init_offsets;
    uint32_t num_init_values;
    uint32_t *init_values;
    /* Property "fref-hz": the reference, for the lock time (HFOSC0) */
    uint32_t fref_hz;
    /*
     * GPIO in "ref-stopped"[n]: PLL n's reference clock has stopped (it
     * cannot lock; it locks again when it returns); GPIO out
     * "lockloss"[n]: PLL n is enabled and its reference stopped (to an
     * ESM event).
     */
    uint32_t ref_stopped;
    qemu_irq lockloss[TI_K3_PLL_MAX];
    bool keep_next_reset;   /* ti_k3_pll_keep_on_reset() */
    /* Fires when the earliest pending lock window ends (notify). */
    QEMUTimer *lock_timer;
    /* Called after each stored guest write (NULL: none). */
    void (*notify)(void *opaque);
    void *notify_opaque;
};

void ti_k3_pll_set_notify(TIK3PllState *s, void (*fn)(void *opaque),
                          void *opaque);
/*
 * Register @off of PLL @slot as stored (0 outside the block); STAT (24h)
 * gives the LOCK bit as a guest reads it now.
 */
uint32_t ti_k3_pll_get_reg(TIK3PllState *s, unsigned slot, hwaddr off);
/*
 * The @mask bits of register @off of PLL @slot set to @value, as the
 * DMSC programs them (no lock, no notify; ignored outside the block).
 */
void ti_k3_pll_set_reg(TIK3PllState *s, unsigned slot, hwaddr off,
                       uint32_t value, uint32_t mask);
/*
 * Spread spectrum: the mean offset of PLL @slot's output from its
 * unmodulated rate, in parts per billion (0: SSMOD off or center spread),
 * and @hz, a rate derived from that PLL's output, with it applied.
 */
int64_t ti_k3_pll_ss_mean_ppb(TIK3PllState *s, unsigned slot);
uint64_t ti_k3_pll_ss_hz(TIK3PllState *s, unsigned slot, uint64_t hz);
/*
 * Spread spectrum's triangle: the cycles a clock derived from PLL @slot,
 * @hz unmodulated, gives between virtual times @ta and @tb (ns) beyond
 * what its mean rate (ti_k3_pll_ss_hz()) gives; 0 with the SSMOD off.
 */
double ti_k3_pll_ss_dev_cycles(TIK3PllState *s, unsigned slot, uint64_t hz,
                               int64_t ta, int64_t tb);
/* The next device reset (a warm reset) leaves every register as it is. */
void ti_k3_pll_keep_on_reset(TIK3PllState *s);
/* The next device reset is a power-on: ti_k3_pll_keep_on_reset() undone. */
void ti_k3_pll_next_reset_cold(TIK3PllState *s);

#endif
