/*
 * TI J7 (J721S2 / J784S4) LPDDR4 DDRSS controllers, register file
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_J7_DDRSS_H
#define HW_MISC_TI_J7_DDRSS_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_J7_DDRSS "ti-j7-ddrss"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7DdrssState, TI_J7_DDRSS)

#define TI_J7_DDRSS_MAX_INST    4
/* CTL at 0x0, PI at 0x2000, PHY at 0x4000 (DENALI_PHY_1820 is 0x5c70) */
#define TI_J7_DDRSS_CFG_SIZE    0x8000
#define TI_J7_DDRSS_SS_SIZE     0x200
/* ctrl_mmr_lp4 (0x100, the dts size); MULTI_DDR_CFG0/1 and DDR_CFG_LOAD
 * (0x100-0x110) are the CTRL_MMR0 stubs (sheet 76 resets 4, 1, 0) */
#define TI_J7_DDRSS_LP4_SIZE    0x100
/* The CTL, VBUS and CFG ECC aggregators, 1 KB each (TRM Table 2-1) */
#define TI_J7_DDRSS_ECC_SIZE    0xc00

/* PHY registers with frequency set fields (TRM Tables 8-17, 8-18: 241) */
#define TI_J7_DDRSS_FS_REGS     256
/* copies of each: PHY_FREQ_SEL_INDEX (2 bits) x chip select (2) */
#define TI_J7_DDRSS_FS_COPIES   8
/* ECC cache lines (TRM 8.2.3.1.4.1) */
#define TI_J7_DDRSS_RID_LINES   128
/* the memory's mode registers: [chip (2)][frequency set point (2)][MR 0-63] */
#define TI_J7_DDRSS_DRAM_MRS    256
/* SDRAM banks of the board in the bridge's path */
#define TI_J7_DDRSS_BANKS       4
/* 64-bit quanta whose stored ECC no longer matches, tracked at most */
#define TI_J7_DDRSS_STALE       64
/* ECC aggregators per DDRSS (CTL, VBUS, CFG) and endpoints per aggregator */
#define TI_J7_DDRSS_ECC_AGGRS   3
#define TI_J7_DDRSS_ECC_EPS     6
#define TI_J7_DDRSS_ECC_EP_REGS 5   /* ECC_CBASS_CTRL 14h ... ERR_STAT2 24h */
#define TI_J7_DDRSS_ECC_EP_WORDS \
    (TI_J7_DDRSS_ECC_AGGRS * TI_J7_DDRSS_ECC_EPS * TI_J7_DDRSS_ECC_EP_REGS)
#define TI_J7_DDRSS_ECC_EP_CNTS \
    (TI_J7_DDRSS_ECC_AGGRS * TI_J7_DDRSS_ECC_EPS * 4)

/* Outputs per controller (TRM appendix 002-interrupts-outputs.csv) */
enum {
    TI_J7_DDRSS_IRQ_CONTROLLER,
    TI_J7_DDRSS_IRQ_V2A_OTHER_ERR,
    TI_J7_DDRSS_IRQ_HS_PHY_GLOBAL_ERROR,
    TI_J7_DDRSS_IRQ_PLL_FREQ_CHANGE_REQ,
    TI_J7_DDRSS_IRQ_GLOBAL_ERROR_FATAL,
    TI_J7_DDRSS_IRQ_GLOBAL_ERROR_NONFATAL,
    TI_J7_DDRSS_IRQ_DRAM_ECC_CORR,
    TI_J7_DDRSS_IRQ_DRAM_ECC_UNCORR,
    TI_J7_DDRSS_IRQ_CTL_ECC_CORR,      /* then CTL uncorr, VBUS, CFG */
    TI_J7_DDRSS_IRQ_CTL_ECC_UNCORR,
    TI_J7_DDRSS_IRQ_VBUS_ECC_CORR,
    TI_J7_DDRSS_IRQ_VBUS_ECC_UNCORR,
    TI_J7_DDRSS_IRQ_CFG_ECC_CORR,
    TI_J7_DDRSS_IRQ_CFG_ECC_UNCORR,
    TI_J7_DDRSS_IRQS
};

/*
 * Sysbus MMIO regions: 0 .. num-inst - 1 the controllers' cfg windows,
 * num-inst .. 2 * num-inst - 1 their ss_cfg windows, then the shared
 * ctrl_mmr_lp4 window, then the num-inst ECC aggregator windows.
 * Sysbus IRQs: TI_J7_DDRSS_IRQS per controller, in the enum's order.
 */
typedef struct TIJ7DdrssState TIJ7DdrssState;

/* An I/O region over a part of a bank: accesses there go through the bridge */
typedef struct TIJ7DdrssOverlay {
    MemoryRegion mr;
    TIJ7DdrssState *s;
    uint64_t off;           /* DDR space offset of the region's start */
} TIJ7DdrssOverlay;

typedef struct TIJ7DdrssBank {
    MemoryRegion ram;       /* the board's RAM, in the model's DDR space */
    TIJ7DdrssOverlay ov[2]; /* beyond the SDRAM size; the watched window */
    hwaddr base;            /* in the system address space */
    uint64_t off;           /* in the DDR space (0 = 0x80000000) */
    uint64_t size;
} TIJ7DdrssBank;

struct TIJ7DdrssState {
    SysBusDevice parent_obj;
    MemoryRegion cfg_mr[TI_J7_DDRSS_MAX_INST];
    MemoryRegion ss_mr[TI_J7_DDRSS_MAX_INST];
    MemoryRegion lp4_mr;
    MemoryRegion ecc_mr[TI_J7_DDRSS_MAX_INST];
    qemu_irq irq[TI_J7_DDRSS_MAX_INST * TI_J7_DDRSS_IRQS];

    uint32_t num_inst;
    uint32_t fhs_cnt;

    uint32_t cfg[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_CFG_SIZE / 4];
    uint32_t ss[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_SS_SIZE / 4];
    uint32_t ecc[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_ECC_SIZE / 4];
    uint32_t lp4[TI_J7_DDRSS_LP4_SIZE / 4];
    /* -d unimp kinds logged, per controller (not migrated) */
    uint32_t unimp_logged[TI_J7_DDRSS_MAX_INST];
    /* frequency handshakes done since the last START, per controller */
    uint32_t fhs_done[TI_J7_DDRSS_MAX_INST];
    /* the next ACK=0 write completes a handshake */
    uint32_t acked[TI_J7_DDRSS_MAX_INST];

    /* PHY frequency set and chip select copies: [reg * COPIES + copy] */
    uint32_t phy_fs[TI_J7_DDRSS_MAX_INST]
                   [TI_J7_DDRSS_FS_REGS * TI_J7_DDRSS_FS_COPIES];
    /* ECC cache lines' Route IDs (ECC_RID_INDX / ECC_RID_VAL) */
    uint16_t ecc_rid[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_RID_LINES];
    /* PERF_CNT1-4; counting SDRAM commands starts when software looks */
    uint32_t perf[TI_J7_DDRSS_MAX_INST][4];
    uint8_t perf_armed[TI_J7_DDRSS_MAX_INST];
    /* the 2-deep 1-bit ECC error FIFO */
    uint32_t ecc1b_adr[TI_J7_DDRSS_MAX_INST][2];
    uint32_t ecc1b_msk[TI_J7_DDRSS_MAX_INST][2];
    uint8_t ecc1b_n[TI_J7_DDRSS_MAX_INST];
    /* the ECC ranges when ECC_EN was set; changed since: a hole to watch */
    uint32_t ecc_snap[TI_J7_DDRSS_MAX_INST][6];
    uint8_t ecc_hole[TI_J7_DDRSS_MAX_INST];
    /* quanta written without their ECC: DDR offset, the data the ECC fits */
    uint64_t stale_off[TI_J7_DDRSS_STALE];
    uint64_t stale_good[TI_J7_DDRSS_STALE];
    uint32_t stale_n;
    uint8_t stale_full_logged;
    /* first error logged (V2A_AERR/OERR/1B/2B logs hold the first) */
    uint8_t log_valid[TI_J7_DDRSS_MAX_INST];
    /*
     * The aggregators' EDC interconnect endpoints behind the serial bus
     * (TRM 12.10.6.3.9-13), [aggregator][RAM ID][register] flat: CTRL,
     * ERR_CTRL1, ERR_CTRL2, ERR_STAT1 (ERR_GRP), ERR_STAT2; their pending
     * counts [aggregator][RAM ID][COR, UNC, INJ_COR, INJ_UNC] (0-3); the
     * status bits software set (W1TS) [aggregator][SEC, DED]; the data of
     * each aggregator's last serial read.
     */
    uint32_t ecc_ep[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_ECC_EP_WORDS];
    uint8_t ecc_cnt[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_ECC_EP_CNTS];
    uint8_t ecc_sw_pend[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_ECC_AGGRS * 2];
    uint32_t ecc_svbus[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_ECC_AGGRS];
    /* the DQS oscillator's periodic timer (TRM 8.2.3.6.10.5.1) */
    QEMUTimer *osc_timer[TI_J7_DDRSS_MAX_INST];
    /* the bridge's AXI bus timeout counter (TRM 8.2.3.1.8) */
    QEMUTimer *to_timer[TI_J7_DDRSS_MAX_INST];
    int64_t to_due[TI_J7_DDRSS_MAX_INST];  /* expiry, ns; 0: not counting */
    /* AXI timeout mode (TRM 8.2.3.1.8) */
    uint8_t to_mode[TI_J7_DDRSS_MAX_INST];
    /*
     * The LPDDR4 mode registers of each controller's memory, written by the
     * init and by WRITE_MODEREG, read by READ_MODEREG: index (chip * 2 +
     * FSP) * 64 + MR; an MR without frequency set point copies uses FSP 0.
     */
    uint8_t dram_mr[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_DRAM_MRS];
    /* MR4 OP7 (TUF) of each chip, bit c: set by a new refresh rate */
    uint8_t dram_tuf[TI_J7_DDRSS_MAX_INST];
    /* MULTI_DDR_CFG0/1 as DDR_CFG_LOAD latched them (reset: 4, 1) */
    uint32_t msmc_cfg0, msmc_cfg1;
    uint8_t msmc_latched;
    /* test inputs (QOM "test-*", see the .c): kept over a reset */
    uint8_t test_axi_hang;
    uint32_t test_global_err;
    uint32_t test_dram_temp;    /* MR4 OP[2:0] of DDRSSn at bits 4 n */

    /* the bridge in the SDRAM path */
    MemoryRegion ddr_root;
    AddressSpace ddr_as;
    TIJ7DdrssBank bank[TI_J7_DDRSS_BANKS];
    uint32_t num_banks;
};

/*
 * The board gives each SDRAM bank it maps: @ram (of @size) is mapped at
 * @base of @sysmem and is DDR space offset @ddr_off (0 = the start of the
 * low region). The bridge then sits in front of the parts it must check.
 */
void ti_j7_ddrss_add_bank(TIJ7DdrssState *s, MemoryRegion *sysmem,
                          hwaddr base, MemoryRegion *ram, uint64_t size,
                          uint64_t ddr_off);
/* DDRSSn_RST (the LPSC's module reset): controller @i back to reset */
void ti_j7_ddrss_reset_inst(TIJ7DdrssState *s, unsigned i);
/* DDR_CFG_LOAD = 0110b: MULTI_DDR_CFG0/1 latched (once until a reset) */
void ti_j7_ddrss_load_msmc_cfg(TIJ7DdrssState *s, uint32_t cfg0,
                               uint32_t cfg1);

#endif
