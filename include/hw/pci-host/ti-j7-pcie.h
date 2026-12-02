/*
 * TI J7 PCIe subsystem (Cadence PCIe controller in TI's wrapper):
 * link state, CP_INTD interrupt aggregation, SERDES PLL access gate
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_PCI_HOST_TI_J7_PCIE_H
#define HW_PCI_HOST_TI_J7_PCIE_H

#include "hw/core/sysbus.h"
#include "hw/timer/ti-k3-cpts.h"
#include "qom/object.h"

#define TYPE_TI_J7_PCIE "ti-j7-pcie"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7PcieState, TI_J7_PCIE)

/* MMIO 0: INTD_CFG; 1: USER_CFG; 2: the controller (DBN_CFG); 3: CPTS. */
#define TI_J7_PCIE_INTD_SIZE    0x1000
#define TI_J7_PCIE_USER_SIZE    0x400
#define TI_J7_PCIE_CORE_SIZE    0x800000
#define TI_J7_PCIE_CPTS_SIZE    TI_K3_CPTS_SIZE

/*
 * GPIOs passed from the CPTS child: inputs "hw-ts-push" 0-7 (HW1-8), outputs
 * "genf" 0, "estf" 0, "ts-comp", "ts-sync".
 */

/*
 * Outputs (sysbus IRQs), in TI's appendix order of GIC SPI inputs
 * (PCIEn: INTID 344 + 12 n + the number below; DPA 666 + n).
 */
enum {
    TI_J7_PCIE_IRQ_LEGACY,          /* PCIE_LEGACY_PULSE */
    TI_J7_PCIE_IRQ_DOWNSTREAM,      /* PCIE_DOWNSTREAM_PULSE */
    TI_J7_PCIE_IRQ_FLR,             /* PCIE_FLR_PULSE */
    TI_J7_PCIE_IRQ_PHY,             /* PCIE_PHY_LEVEL */
    TI_J7_PCIE_IRQ_LOCAL,           /* PCIE_LOCAL_LEVEL */
    TI_J7_PCIE_IRQ_ERROR,           /* PCIE_ERROR_PULSE */
    TI_J7_PCIE_IRQ_LINK_STATE,      /* PCIE_LINK_STATE_PULSE */
    TI_J7_PCIE_IRQ_PWR_STATE,       /* PCIE_PWR_STATE_PULSE */
    TI_J7_PCIE_IRQ_PTM,             /* PCIE_PTM_VALID_PULSE */
    TI_J7_PCIE_IRQ_HOT_RESET,       /* PCIE_HOT_RESET_PULSE */
    TI_J7_PCIE_IRQ_CPTS,            /* PCIE_CPTS_PEND (level) */
    TI_J7_PCIE_IRQ_DPA,             /* PCIE_DPA_PULSE */
    TI_J7_PCIE_IRQ_NUM,
};

/* Whether the SERDES PLL that serves PCIe @index is locked. */
typedef bool (*TIJ7PcieSerdesReady)(void *opaque, unsigned index);
/*
 * The control module's PCIe@index control register (J784S4 CTRL_MMR0
 * PCIEn_CTRL: GENERATION_SEL 1:0, MODE_SEL 7, LANE_COUNT 9:8), whose
 * fields are the controller's strap inputs.
 */
typedef uint32_t (*TIJ7PcieCtrl)(void *opaque, unsigned index);
/*
 * An access to a register this model leaves to the SoC's store of TI's
 * reset values (the unmodelled map); @addr is the system address.
 */
typedef MemTxResult (*TIJ7PcieFallback)(void *opaque, hwaddr addr,
                                        bool write, uint64_t *value,
                                        unsigned size, MemTxAttrs attrs);

struct TIJ7PcieState {
    SysBusDevice parent_obj;

    MemoryRegion intd_mr;
    MemoryRegion user_mr;
    MemoryRegion core_mr;
    MemoryRegion cpts_mr;
    qemu_irq irq[TI_J7_PCIE_IRQ_NUM];
    TIK3CptsState cpts;

    /* properties */
    uint32_t index;
    uint64_t intd_base;
    uint64_t user_base;
    uint64_t core_base;
    bool serdes_gate;

    /* set by the SoC before realize (may be NULL) */
    TIJ7PcieSerdesReady serdes_ready;
    TIJ7PcieFallback fallback;
    TIJ7PcieCtrl ctrl;
    void *opaque;

    /* CP_INTD */
    uint32_t intd_enable[3];
    uint32_t intd_level[2];         /* SYS_0/1 inputs: controller levels */
    uint32_t intd_status2;          /* SYS_2: latched pulses */
    bool group_active[TI_J7_PCIE_IRQ_NUM];
    /* pulses sent per output (read-only QOM "pulse-count-*", for tests) */
    uint32_t pulses[TI_J7_PCIE_IRQ_NUM];

    /* USER_CFG */
    uint32_t cmd_status;
    uint32_t rstcmd;
    uint32_t eoi_vector;

    /* LTSSM: when LINK_TRAINING_ENABLE was set (virtual ns), or -1 */
    int64_t train_start;

    /* DBN_CFG: LM VENDOR_ID_REG, RC_BAR_CONFIG_REG; the RC header words */
    uint32_t lm_vendor_id;
    uint32_t rc_bar_cfg;
    uint32_t rc_did;
    uint32_t rc_class;
    uint32_t rc_bar[2];
    uint32_t rc_io;                 /* IO_BASE_LIMIT IBR/ILR */
    uint32_t rc_sec_status;         /* IO_BASE_LIMIT 31:24 */
    uint32_t rc_pref;               /* PREFETCH_BASE_LIMIT */
    uint32_t rc_pref_upper[2];      /* PREFETCH_BASE/LIMIT_UPPER */
    uint32_t rc_io_upper;           /* IO_BASE_LIMIT_UPPER */
};

#endif
