/*
 * TI K3 RTI: the digital windowed watchdog (DWWD) of the RTI module
 *
 * See hw/watchdog/ti-k3-rti.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_WATCHDOG_TI_K3_RTI_H
#define HW_WATCHDOG_TI_K3_RTI_H

#include "hw/core/sysbus.h"
#include "hw/core/ptimer.h"
#include "hw/core/clock.h"
#include "qom/object.h"

#define TYPE_TI_K3_RTI "ti-k3-rti"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3RtiState, TI_K3_RTI)

#define TI_K3_RTI_MMIO_SIZE     0x100
/* RTIGCTRL .. RTIINTFLAG (0x00-0x8c): the counter blocks' registers */
#define TI_K3_RTI_PLAIN_REGS    (0x90 / 4)
/* RTIINTCLRENABLE .. RTICOMP3CLR (0xac-0xbc) */
#define TI_K3_RTI_PLAIN_REGS_HI 5
/* the two counter blocks, the capture event sources (TRM 12.9.2.2.1) */
#define TI_K3_RTI_BLOCKS        2

struct TIK3RtiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    /* Ticks until the down counter passes 0: RTIDWDCNTR + 1. */
    ptimer_state *ptimer;

    Clock *clk;           /* the RTI clock; unconnected: freq_hz */
    uint32_t freq_hz;
    /*
     * The ESM event RTI_INTR_WWD drives (TRM appendix: ESM0 685-703,
     * MCU_ESM0 104/105): link "esm" and property "esm-event". When set,
     * a watchdog event pulses it. With "fallback-reset" on (off by
     * default; the J784S4 boards turn it on where no R5 SPL sets the ESM
     * up) QEMU's watchdog action is taken when the ESM does not assert
     * its error pin for the event.
     */
    Object *esm;
    uint32_t esm_event;
    bool fallback_reset;
    /*
     * The LPSC that gates the counter (TRM 12.9.2.2.4): link "psc" and
     * property "lpsc"; GPIO in "lpsc-on" takes that LPSC's edges.
     */
    Object *psc;
    uint32_t lpsc;
    /* the counter runs: enabled, LPSC in Enable, clock not 0 Hz */
    bool counting;
    /* the QOM child name, for traces */
    const char *name;

    bool dwdctrl_written;
    bool enabled;
    bool key_armed;
    bool nmi;           /* unused: the line is a pulse; kept for the vmstate */
    uint32_t prld;
    uint32_t status;
    uint32_t wdkey;
    /* RTIDWWDRXNCTRL / RTIDWWDSIZECTRL as written, and as in effect */
    uint32_t rxn;
    uint32_t rxn_cur;
    uint32_t size;
    uint32_t size_cur;
    /* DWDPRLD at the last enable or service: sets the window */
    uint32_t prld_cur;

    /*
     * The register values; for RTIUCn the value latched by the last
     * RTIFRCn read, for RTICAUCn the one latched by the last RTICAFRCn read
     */
    uint32_t plain[TI_K3_RTI_PLAIN_REGS];
    uint32_t plain_hi[TI_K3_RTI_PLAIN_REGS_HI];

    /* Counter blocks 0 and 1 (TRM 12.9.2.2.1), brought up to date lazily */
    uint32_t frc[TI_K3_RTI_BLOCKS];     /* free running counters */
    uint32_t uc[TI_K3_RTI_BLOCKS];      /* up counters, as they count */
    uint32_t cauc[TI_K3_RTI_BLOCKS];    /* UCn at the last capture event */
    bool tb_open;       /* TBEXT: the NTU edge window has opened */
    int64_t cb_ns;      /* QEMU_CLOCK_VIRTUAL time of the tick base */
    uint64_t cb_ticks;  /* RTI_FCLK ticks counted since cb_ns */
    uint32_t cb_hz;     /* RTI_FCLK since cb_ns; 0: LPSC off or no clock */
};

#endif
