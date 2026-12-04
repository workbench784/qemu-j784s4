/*
 * TI McASP (Multichannel Audio Serial Port), configuration port
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_AUDIO_TI_MCASP_H
#define HW_AUDIO_TI_MCASP_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_MCASP "ti-mcasp"
OBJECT_DECLARE_SIMPLE_TYPE(TIMcaspState, TI_MCASP)

/* the CFG port window (TRM SPRUJ52E Table 2-1, MCASPn_CFG) */
#define TI_MCASP_CFG_SIZE       0x2000
#define TI_MCASP_NUM_SER        16      /* SRCTL0-15, XBUF0-15, RBUF0-15 */
#define TI_MCASP_NUM_PINS       32      /* PFUNC/PDIR/PDOUT/PDIN bits */
#define TI_MCASP_DIT_WORDS      24      /* DITCSRA/B, DITUDRA/B 0-5 */
/* the DATA port (MCASPn_DMA: CFG base + 0x8000, TRM Table 10-216) */
#define TI_MCASP_DAT_OFFSET     0x8000
#define TI_MCASP_DAT_SIZE       0x1000
#define TI_MCASP_AFIFO_WORDS    64      /* WFIFO, RFIFO (12.5.2.3.12) */
#define TI_MCASP_AUXCLK_HZ      24576000

struct TIMcaspState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion dat;           /* DATA port, sysbus mmio 1 */
    qemu_irq irq_tx;            /* MCASPn_XMIT_INTR_PEND (level) */
    qemu_irq irq_rx;            /* MCASPn_REC_INTR_PEND (level) */
    qemu_irq dma_tx;            /* AXEVT to PDMA_MCASP (pulse per event) */
    qemu_irq dma_rx;            /* AREVT */
    QEMUTimer *xtimer, *rtimer; /* one tick per time slot */
    QEMUTimer *xchk, *rchk;     /* the clock failure checks' measurement */
    qemu_irq pin_out[TI_MCASP_NUM_PINS];
    qemu_irq clkstop_ack;       /* clock stop acknowledge to the LPSC */

    /* properties */
    uint32_t id;                /* instance number, for the log */
    uint32_t auxclk_hz;         /* AUXCLK, before HCLKXDIV/HCLKRDIV */
    uint32_t sysclk_hz;         /* the interface clock (VBUSP) */

    /* registers (TI's register workbook, sheet 156_MCASP0) */
    uint32_t pwridlesysconfig;
    uint32_t pfunc, pdir, pdout;
    uint32_t pin_in;            /* external pin levels (gpio inputs) */
    uint32_t pin_level;         /* last levels sent on pin_out */
    uint32_t gblctl;
    uint32_t amute, dlbctl, ditctl;
    uint32_t rmask, rfmt, afsrctl, aclkrctl, ahclkrctl, rtdm, rintctl;
    uint32_t rstat, rclkchk, pidtctl;
    uint32_t xmask, xfmt, afsxctl, aclkxctl, ahclkxctl, xtdm, xintctl;
    uint32_t xstat, xclkchk, xevtctl;
    uint32_t xcnt, rcnt;        /* XCLKCHK.XCNT, RCLKCHK.RCNT */
    uint32_t dit[TI_MCASP_DIT_WORDS];
    uint32_t srctl[TI_MCASP_NUM_SER];   /* DISMOD, SRMOD and XRDY (bit 4) */
    uint32_t xrbuf[TI_MCASP_NUM_SER];
    uint32_t wfifoctl, rfifoctl;

    /* the data path */
    int32_t xpos, rpos;         /* slot in the frame, -1 before the first */
    int64_t xnext, rnext;       /* virtual ns of the next slot tick */
    uint32_t xrsr[TI_MCASP_NUM_SER];    /* word in the shift register */
    uint32_t wfifo[TI_MCASP_AFIFO_WORDS], wlvl, whead;
    uint32_t rfifo[TI_MCASP_AFIFO_WORDS], rlvl, rhead;
    uint32_t wev_left, rev_left;    /* words left of the host's event */
    bool cs_req, cs_ack;        /* LPSC clock stop request, acknowledge */
    bool xmreq, rmreq;          /* McASP request the AFIFO has not served */
};

#endif
