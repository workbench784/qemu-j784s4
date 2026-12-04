/*
 * TI J784S4 VPAC (Vision Pre-processing Accelerator) configuration space.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_VPAC_H
#define HW_MISC_TI_J784S4_VPAC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"
#include "exec/memattrs.h"

#define TYPE_TI_J784S4_VPAC "ti-j784s4-vpac"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4VpacState, TI_J784S4_VPAC)

/* VPAC0 0x03800000, VPAC1 0x03C00000: 2 MiB of configuration space */
#define TI_VPAC_WINDOW_SIZE     0x200000
/* INTD outputs VPAC_LEVEL_OUT_0-5 (TRM SPRUJ52E 6.7.2.4) */
#define TI_VPAC_NUM_OUT         6
#define TI_VPAC_NUM_PIPES       7
/* named GPIO inputs: INTD event k * 32 + bit (groups 0-7, Table 6-119) */
#define TI_VPAC_INTD_EVENT      "intd-event"
#define TI_VPAC_NUM_EVENTS      256
/* named GPIO inputs: UTC LOCALOUT by channel_number (UTC1 0-63, UTC0 64-95) */
#define TI_VPAC_UTC_LOCAL       "utc-local"
#define TI_VPAC_NUM_UTC_CHANS   96
/* HTS debug triggers (TRM 6.7.2.10; ti-j784s4-vpac-top.c.inc) */
#define TI_VPAC_DBG_IN          "hts-dbg-in"    /* 0 EMU0, 1 ext sync */
#define TI_VPAC_DBG_OUT         "hts-dbg-out"   /* dbg_attn, halted, EMU0 */
#define TI_VPAC_NUM_DBG_OUT     3
/* HTS spare schedulers 0/1, the external host's SPARE_PEND (TRM 6.7.2.8.5) */
#define TI_VPAC_SPARE_PEND      "hts-spare-pend"
#define TI_VPAC_NUM_SPARE_PEND  2
/* their external channel start (out; START_LOOP_BACK keeps it low) */
#define TI_VPAC_SPARE_START     "hts-spare-start"
/* words of the register table (ti-j784s4-vpac-regs.c.inc) */
#define TI_VPAC_NWORDS          79514
/* LDC0's own RAMs: the mesh, then luma and chroma (ti-j784s4-vpac-ldc.c) */
#define TI_VPAC_LDC_PONG_WORDS  (1280 + 2 * 7168)
#define TI_VPAC_VISS_HIST_WORDS 128   /* NSF4V RAWHIST HIST_j, one bank */

/*
 * LDC0_M_MST's VBUSM read of channel @chan (TRM 6.7.4.2.20 chanid[1:0]:
 * 0 mesh, 1 luma, 2 chroma) as the SoC's interconnect carries it (its QoS
 * map, a PVU); unset: a plain read on the system address space.
 */
#define TI_VPAC_LDC_CHAN_MESH   0
#define TI_VPAC_LDC_CHAN_LUMA   1
#define TI_VPAC_LDC_CHAN_CHROMA 2
typedef MemTxResult (*TIVpacLdcRead)(void *opaque, int vpac, unsigned chan,
                                     uint64_t addr, void *buf, unsigned len,
                                     MemTxAttrs attrs);

/*
 * The ECC aggregators of the VPAC's LUT RAMs (appendix sheet 9:
 * VPACn_VPAC_TOP_VPAC_LDC0_KSDW_ECC_AGGR, ..._VISS0_KSDW_ECC_AGGR): a
 * VBUSP read of a LUT window reads the RAM rows behind it; the SoC hands
 * each such read to the aggregator, which returns the data the read gets.
 */
#define TI_VPAC_ECC_LDC         0
#define TI_VPAC_ECC_VISS        1
typedef uint64_t TIVpacEccReadFn(void *opaque, int aggr, unsigned ram,
                                 uint32_t row, uint64_t v);

typedef struct TIVpacPipeTimer {
    struct TIJ784S4VpacState *s;
    int p;
} TIVpacPipeTimer;

struct TIJ784S4VpacState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq out[TI_VPAC_NUM_OUT];
    QEMUTimer pipe_timer[TI_VPAC_NUM_PIPES];
    QEMUTimer wdt_timer[TI_VPAC_NUM_PIPES];
    TIVpacPipeTimer ptimer[TI_VPAC_NUM_PIPES];
    uint32_t pipe_active;       /* pipelines started, not yet done */
    uint32_t pipe_stalled;      /* active, held by a gated accelerator */
    uint32_t vals[TI_VPAC_NWORDS];
    uint32_t ldc_pong[TI_VPAC_LDC_PONG_WORDS];  /* bank not selected */
    MemoryRegion viss_iomem;    /* VISS0 window (ti-j784s4-vpac-viss.c) */
    uint32_t viss_track;        /* VISS histogram reads in progress */
    uint32_t viss_h3a_key;      /* VISS H3A_ADVANCED ID last written */
    uint32_t viss_hist_hw;      /* raw-histogram bank the datapath has */
    uint32_t viss_hist_bank[TI_VPAC_VISS_HIST_WORDS]; /* that bank */
    uint32_t viss_xy_halt;      /* VISS frame halted at RAWFE DBG_HWBP */
    uint32_t dbg_in;            /* HTS debug trigger inputs seen (top) */
    uint32_t pipe_frozen;       /* stopped by a debug halt (top) */
    int64_t pipe_left_ns[TI_VPAC_NUM_PIPES];    /* their time still to run */
    qemu_irq dbg_out[TI_VPAC_NUM_DBG_OUT];
    uint32_t spare_pend;        /* SPARE_PEND_0/1 input levels */
    uint32_t link_n[16];        /* HWA12-27: CHANNEL_LINK_EN task dones taken */
    qemu_irq spare_start[TI_VPAC_NUM_SPARE_PEND];
    /* NF clock stop handshake with the VPAC's LPSC (ti-j784s4-vpac-nf.c.inc) */
    qemu_irq nf_cs_ack_out;
    bool nf_cs_req;
    bool nf_cs_ack;

    uint32_t instance;
    uint32_t frame_ns;          /* simulated time from PIPE_EN to done */
    uint64_t clk_hz;            /* VPAC MAIN_CLK, for the HTS watchdog */
    uint16_t ldc_requester_id;  /* LDC0_M_MST's MemTxAttrs.requester_id */
    Object *ldc_fwl;            /* the SoC firewalls ("blocked" count) */
    TIVpacLdcRead ldc_read;     /* the SoC's LDC0_M_MST path, or NULL */
    void *ldc_read_opaque;
    TIVpacEccReadFn *ecc_read;  /* ti_vpac_set_ecc_read() */
    void *ecc_opaque;
};

/* The aggregator side of the LUT RAMs' reads (see TIVpacEccReadFn) */
void ti_vpac_set_ecc_read(TIJ784S4VpacState *s, TIVpacEccReadFn *fn,
                          void *opaque);
/* The ECC wrapper endpoints of aggregator @aggr that have a LUT window */
bool ti_vpac_ecc_ram_has_window(int aggr, unsigned ram);

#endif
