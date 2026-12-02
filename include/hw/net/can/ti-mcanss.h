/*
 * TI MCANSS: the K3 wrapper around a Bosch M_CAN core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/can/ti-mcanss.c for provenance and limits.
 */

#ifndef HW_NET_CAN_TI_MCANSS_H
#define HW_NET_CAN_TI_MCANSS_H

#include "hw/core/sysbus.h"
#include "hw/net/can/m_can.h"
#include "hw/misc/ti-k3-safety.h"
#include "qom/object.h"

#define TYPE_TI_MCANSS "ti-mcanss"
OBJECT_DECLARE_SIMPLE_TYPE(TIMcanssState, TI_MCANSS)

/* sysbus MMIO regions */
enum {
    TI_MCANSS_MMIO_SS,      /* wrapper registers */
    TI_MCANSS_MMIO_CORE,    /* M_CAN registers */
    TI_MCANSS_MMIO_MRAM,    /* message RAM */
    TI_MCANSS_MMIO_ECC,     /* the message RAM's ECC aggregator */
};
/*
 * sysbus IRQs: m_can_int0, m_can_int1, EXT_TS_ROLLOVER_LVL_INT_0, then
 * ECC_CORR_LVL_INT_0 and ECC_UNCORR_LVL_INT_0 (TRM Table 12-363). Named
 * GPIO outputs "fe" 0-2 and "tx-dma" 0-2: the core's (m_can.h).
 */
#define TI_MCANSS_IRQ_ROLLOVER  2
#define TI_MCANSS_IRQ_ECC_CORR  3
#define TI_MCANSS_IRQ_ECC_UNCORR 4
/* ECC aggregator RAM IDs (workbook sheet 155 SEC_STATUS_REG0) */
#define TI_MCANSS_ECC_MSGMEM    0
#define TI_MCANSS_ECC_EDC_VBUSS 1

#define TI_MCANSS_SS_SIZE       0x100

struct TIMcanssState {
    SysBusDevice parent_obj;

    MCanState core;
    TIK3SafetyState ecc;    /* TYPE_TI_K3_ECC_AGGR, 2 RAMs */
    MemoryRegion ss_mr;
    qemu_irq rollover_irq;
    qemu_irq ecc_irq[2];
    QEMUTimer *ts_timer;

    uint32_t ctrl;
    uint32_t irs;
    uint32_t ie;
    uint32_t prescaler;
    uint32_t unserviced;
    int64_t ts_base_ns;
    uint64_t ts_offset;         /* ticks counted before ts_base_ns */
    uint64_t ts_rollovers;

    /*
     * Power down (TRM SPRUJ52E 12.4.4.3.3.8): named GPIO inputs
     * "clkstop-req" (the PSC's clock stop request, level) and
     * "dbg-suspend" (the debug suspend request, level); outputs
     * "clkstop-ack" (to the PSC, level) and "wakeup-req" (level).
     */
    qemu_irq clkstop_ack_out;
    qemu_irq wakeup_out;
    bool psc_req;
    bool dbg_susp;
    bool core_ack;
    bool wakeup;

    uint32_t iclk_hz;
    bool fd;
};

/*
 * The MCANSS module reset (its LPSC entering SwRstDisable or SyncReset):
 * wrapper, M_CAN core and ECC aggregator.
 */
void ti_mcanss_module_reset(TIMcanssState *s);

#endif
