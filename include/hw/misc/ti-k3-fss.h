/*
 * TI K3 Flash Subsystem (FSS): the general registers and the data regions
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_FSS_H
#define HW_MISC_TI_K3_FSS_H

#include "hw/core/sysbus.h"
#include "hw/misc/ti-k3-ctrlmmr.h"
#include "hw/misc/ti-k3-psc.h"
#include "qom/object.h"

#define TYPE_TI_K3_FSS "ti-k3-fss"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3FssState, TI_K3_FSS)

#define TI_K3_FSS_PATHS 2       /* FSS0 (OSPI0 or HyperBus), FSS1 (OSPI1) */
#define TI_K3_FSS_ERR_STACK 4

/*
 * One general register block: the FSS's own fss_genregs (sheet 118) or
 * MCU_FSS0_FSAS_0's fss_fsas_genregs (sheet 119, on the FSS0 path: TRM
 * Figure 12-135); the same layout, the FSAS's with FRAG_ADR / FRAG_CTL and
 * no REVISION
 */
typedef struct TIK3FssGenRegs {
    TIK3FssState *fss;
    bool fsas;
    qemu_irq irq;

    uint32_t sysconfig;
    uint32_t raw;
    uint32_t enable;
    uint32_t rgstrt;
    uint32_t rgsiz;
    uint32_t frag_adr;                  /* FSAS only */
    uint32_t frag_ctl;                  /* FSAS only */
    uint32_t ecc_adr[TI_K3_FSS_ERR_STACK];
    uint32_t ecc_type[TI_K3_FSS_ERR_STACK];
    uint32_t wrt_type[TI_K3_FSS_ERR_STACK];
    uint8_t ecc_n;
    uint8_t wrt_n;
    bool logged_ecc;
} TIK3FssGenRegs;

#define TI_K3_FSS_OTFA_WORDS 0x8c   /* REVID 000h ... RMWRMCNT 22Ch */

/* MCU_FSS0_FSAS_0's fss_fsas_otfa_regs (sheet 119), at 4702 0000h */
typedef struct TIK3FssOtfa {
    qemu_irq irq;                   /* MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND */
    uint32_t regs[TI_K3_FSS_OTFA_WORDS];    /* stored words (not ISR..IEC) */
    uint32_t isr;                   /* raw events */
    uint32_t ien;                   /* enables (IES / IEC) */
    bool logged_crypto;
} TIK3FssOtfa;

struct TIK3FssState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    MemoryRegion fsas_mmio;
    MemoryRegion otfa_mmio;
    MemoryRegion boot[TI_K3_FSS_PATHS];     /* region 1, 128 MiB each */
    MemoryRegion ext[TI_K3_FSS_PATHS];      /* region 0, 4 GiB each */
    DeviceState *ospi[TI_K3_FSS_PATHS];
    MemoryRegion *dac[TI_K3_FSS_PATHS];
    DeviceState *hbmc;                      /* the HyperBus controller */
    MemoryRegion *hb_data;                  /* its data port */
    TIK3CtrlMmrState *ctrlmmr;
    uint32_t fss_ctrl_offset;

    TIK3FssGenRegs gen;                     /* fss_genregs */
    TIK3FssGenRegs fsas;                    /* fss_fsas_genregs */
    TIK3FssOtfa otfa;                       /* fss_fsas_otfa_regs */
    bool logged_hb;

    /*
     * The data paths' power gate (TRM 12.3.1.4.3): the PSC of the
     * interfaces' LPSCs and the machine's psc-gate mode (0 off, 1 log,
     * 2 on); "lpsc-ospi0/1", "lpsc-hyperbus" their LPSCs (Table 5-13)
     */
    TIK3PscState *psc;
    uint8_t psc_gate;
    uint8_t lpsc_ospi[TI_K3_FSS_PATHS];
    uint8_t lpsc_hb;
    bool logged_gate[TI_K3_FSS_PATHS];
};

#endif
