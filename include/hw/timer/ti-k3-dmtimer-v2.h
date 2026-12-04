/*
 * TI K3 DM timer, v2 register layout (DMTIMER1MS, TIDR 0x50003900)
 *
 * See hw/timer/ti-k3-dmtimer-v2.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_TIMER_TI_K3_DMTIMER_V2_H
#define HW_TIMER_TI_K3_DMTIMER_V2_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_DMTIMER_V2 "ti-k3-dmtimer-v2"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DmTimerV2State, TI_K3_DMTIMER_V2)

#define TI_K3_DMTIMER_V2_MMIO_SIZE 0x400

/*
 * Lines besides the sysbus interrupt (TIMER_INTR_PEND, level):
 * outputs "pwm" (TIMER_PWM_OUT: the PWM / event output, which drives the
 * TIMERIO pin muxes, the cascade input of the next timer and, for some
 * timers, TIMESYNC_INTRTR0) and "gpocfg" (TCLR GPO_CFG, the
 * timer_gpocfg port); inputs "capture" (PIEVENTCAPT, the capture pin
 * selected by CTRL_MMR TIMERn_CTRL CAP_SEL), "cascade-clk" (an edge
 * clock: the previous timer's PWM output, or a CPTS GENF line its CLK_SEL
 * picks) and "cascade-en" (CTRL_MMR TIMERn_CTRL CASCADE_EN or a GENF
 * CLK_SEL: count "cascade-clk" rising edges instead of the functional
 * clock) and
 * "mod-rst" (timer_mod_g_rst_n, the module reset of the timer's LPSC,
 * TRM 5.3.2: a high level or pulse resets the timer's registers).
 */
#define TI_K3_DMTIMER_V2_PWM        "pwm"
#define TI_K3_DMTIMER_V2_GPOCFG     "gpocfg"
#define TI_K3_DMTIMER_V2_CAPTURE    "capture"
#define TI_K3_DMTIMER_V2_CASCADE_CLK "cascade-clk"
#define TI_K3_DMTIMER_V2_CASCADE_EN "cascade-en"
#define TI_K3_DMTIMER_V2_MOD_RST    "mod-rst"
#define TI_K3_DMTIMER_V2_SUSPEND    "suspend"

struct TIK3DmTimerV2State {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq pwm;
    qemu_irq gpocfg;
    /* the next counter event (match, overflow, wrap) */
    QEMUTimer *timer;
    /* the end of the posted-write window (TWPS) */
    QEMUTimer *wp_timer;
    /* the end of a posted TCLR ST 1 -> 0 write's latency */
    QEMUTimer *stop_timer;
    QEMUTimer *pulse_timer;     /* end of a PT 0 pulse */

    /* the functional clock; unconnected: freq_hz */
    Clock *clk;
    uint32_t freq_hz;
    /* the QOM child name, for traces */
    const char *name;

    uint32_t tiocp_cfg;
    uint32_t irq_eoi;
    uint32_t irq_raw;
    uint32_t irq_enable;
    uint32_t irq_wakeen;
    uint32_t tclr;
    /* TCRR while the counter does not count on the functional clock */
    uint32_t tcrr;
    uint32_t tldr;
    uint32_t tmar;
    uint32_t tcar1;
    uint32_t tcar2;
    uint32_t tsicr;
    uint32_t twps;
    uint32_t tpir;
    uint32_t tnir;
    uint32_t tcvr;
    /* TCVR before its pending posted write (TRM 12.9.3.3.12.1.1 Note) */
    uint32_t tcvr_old;
    uint32_t tocr;
    uint32_t towr;

    /*
     * Counting on the functional clock: the counter was seg_cnt at
     * seg_ns (virtual ns, a tick edge) and counts at seg_hz; ticks before
     * next_k of the segment are done (their events taken).
     */
    int64_t seg_ns;
    uint32_t seg_cnt;
    uint32_t seg_hz;
    uint64_t next_k;
    /* when the event timer last ran (it is not re-armed sooner than 1 us) */
    int64_t last_cb_ns;

    /* the PWM output level; toggle with TRG 2 waits for an overflow */
    bool pwm_level;
    bool pwm_ovf_seen;
    /* TRG cleared while running: modulation stops at the next overflow */
    bool pwm_stop_pending;
    bool pulse_pending;         /* a PT 0 pulse is out */
    bool pulse_idle;            /* the level it returns to */
    bool stop_pending;          /* posted stop not yet in effect */
    /* capture input level and captures since the edge logic was reset */
    bool cap_level;
    uint8_t cap_count;
    /* cascade: counting the previous timer's PWM edges */
    bool cascade_en;
    bool cascade_clk;
    bool suspend;               /* PI_SUSPEND (emulation halt) */
    uint32_t presc_cnt;
    /*
     * 16-bit access (TRM 12.9.3.3.12): the upper half captured by an
     * LSB16 read of TCRR/TCAR1/TCAR2 and the held LSB16 write of a
     * register whose write must be complete; *_reg is the register's
     * offset, 0xffff for none.
     */
    uint16_t rd_msb;
    uint16_t rd_msb_reg;
    uint16_t wr_lsb;
    uint16_t wr_lsb_reg;

    /* LOG_UNIMP / LOG_GUEST_ERROR given once (not migrated) */
    bool unimp_idle_logged;
    bool storm_logged;
};

#endif
