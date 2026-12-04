/*
 * TI K3 Data Routing Unit (DRU): the J784S4's DRU0, C71SS DRU4-7,
 * DMPAC0_DRU_0 and the VPAC UTC DRUs (UTC0 RT, UTC1 NRT of VPAC0 and VPAC1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DMA_TI_K3_DRU_H
#define HW_DMA_TI_K3_DRU_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/dma/ti-k3-psil.h"

#define TYPE_TI_K3_DRU "ti-k3-dru"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DruState, TI_K3_DRU)

/* DRU0 32 (TRM Figure 10-52), VPAC UTC1 64 (TRM 6.7.2.6) */
#define TI_K3_DRU_MAX_CHANS     64
#define TI_K3_DRU_QUEUES        7   /* most: DRU0's QUEUE_CFG_j, j 0-6 */
#define TI_K3_DRU_FIFO          4   /* current TR + 3 DEBUG NEXT_TR sets */
#define TI_K3_DRU_SETS          3   /* nonatomic submission sets (k) */
#define TI_K3_DRU_TR_SIZE       64
#define TI_K3_DRU_MMIO_SIZE     0x100000
/* DRU0's CMMU/uTLB registers: 33 single ones + 4 uTLB arrays of 8 */
#define TI_K3_DRU_MMU_SLOTS     65
/* a 64-byte secondary TR (SECTR 1, DRU_CAPABILITIES' maximum): 8 offsets */
#define TI_K3_DRU_SEC_OFFSETS   8

typedef struct TIK3DruChan {
    uint64_t cfg;               /* CHNRT CFG */
    uint64_t choes0;            /* CHNRT CHOES0 */
    uint64_t chst_sched;        /* CHNRT CHST_SCHED */
    uint32_t ctl;               /* CHRT_CTL bits 31:28 */
    uint64_t status_det;        /* error TYPE/INFO and CMD_ID (15:0) */
    uint64_t status_cnt;        /* CHRT_STATUS_CNT */
    uint8_t fifo[TI_K3_DRU_FIFO][TI_K3_DRU_TR_SIZE];
    uint8_t fifo_head;
    uint8_t fifo_len;
    uint8_t set[TI_K3_DRU_SETS][TI_K3_DRU_TR_SIZE];
    uint64_t tr_done;           /* bytes of the head TR done */
    uint64_t tr_allow[2];       /* how far triggers 0/1 let the TR go */
    uint32_t trig_cnt[3];       /* pending global 0, global 1, local 0 */
    bool tr_err;                /* the head TR had an error */
    bool err_paused;            /* PAUSE_ON_ERR paused it (CTL PAUSE) */
    bool cause_err;             /* DRU_CAUSE T_ERR */
    bool psil_enabled;          /* PSI-L destination thread enabled */
    /* the head TR's secondary TR (FMTFLAGS SECTR), fetched before its read */
    bool sec_loaded;
    uint8_t sec_n;              /* multiple buffer interleave: offsets */
    uint64_t sec_addr;          /* the secondary TR's ADDR */
    uint32_t sec_off[TI_K3_DRU_SEC_OFFSETS];
} TIK3DruChan;

struct TIK3DruState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    QEMUBH *bh;                 /* the TRs run here, never in a write */
    QEMUTimer *slice;           /* the next slice of work */
    uint64_t budget;            /* bytes left in this slice */
    qemu_irq complete[TI_K3_DRU_MAX_CHANS];
    qemu_irq error[TI_K3_DRU_MAX_CHANS];
    qemu_irq local_out[TI_K3_DRU_MAX_CHANS];
    qemu_irq prot_err;

    uint32_t num_chans;
    uint32_t num_queues;
    uint64_t pid;
    uint64_t capabilities;
    bool cpu_submit;            /* PRI_MASK0, MMU, CHCORE sets exist */
    bool forced_teardown;       /* CHRT_CTL FORCED_TEARDOWN exists */
    bool pri_mask0_reg;         /* PRI_MASK0 without cpu_submit (VPAC UTC) */
    uint16_t route_id;
    uint16_t initiator_tag;
    char *name;

    uint64_t pri_mask0;
    uint64_t queue_cfg[TI_K3_DRU_QUEUES];
    uint64_t mmu[TI_K3_DRU_MMU_SLOTS];  /* dru_mmu/dru_utlb, stored */
    TIK3DruChan chan[TI_K3_DRU_MAX_CHANS];
    bool fmt_logged;
    bool mmu_logged;

    void (*event)(void *opaque, uint32_t gevt);
    void *event_opaque;

    /*
     * The UDMAP whose external channels feed it TRs over PSI-L ("udmap"
     * link) and its channels' first destination thread ("psil-thread",
     * DRU0: 0xC800, TRM Table 5-71 MSMC); none: no PSI-L TRs.
     */
    TIK3UdmapState *udmap;
    uint32_t psil_thread;
};

/*
 * Where a channel's PSI-L global event (CHOES0_j EVT_NUM) goes: the SoC's
 * event transport (an INTA or the global event fabric). 0xFFFF sends none.
 */
void ti_k3_dru_set_event_route(TIK3DruState *s,
                               void (*fn)(void *opaque, uint32_t gevt),
                               void *opaque);

#endif
