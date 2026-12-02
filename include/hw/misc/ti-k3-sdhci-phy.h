/*
 * TI K3 SDHCI PHY register-file stub (AM64x)
 *
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_SDHCI_PHY_H
#define HW_MISC_TI_K3_SDHCI_PHY_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/bitmap.h"

#define TYPE_TI_K3_SDHCI_PHY "ti-k3-sdhci-phy"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3SdhciPhyState, TI_K3_SDHCI_PHY)

#define TI_K3_SDHCI_PHY_SIZE 0x400

struct TIK3SdhciPhyState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t regs[TI_K3_SDHCI_PHY_SIZE / 4];
    /* Registers whose first write was logged (not reset, not migrated). */
    DECLARE_BITMAP(logged, TI_K3_SDHCI_PHY_SIZE / 4);
    /* QOM path, set at realize: names the instance in logs and traces */
    char *path;
    /*
     * Property itap-fail-mask: bit n set, the receive sample point
     * ITAPDLYSEL n fails while the DLL is on (PHY_CTRL1 ENDLL); output
     * GPIO "rx-fail" (to the host's "data-crc-error") is then high.
     */
    uint32_t itap_fail_mask;
    qemu_irq rx_fail;
    /*
     * Property ti-regs (J784S4): "j784s4-mmcsd0" / "-mmcsd1" give
     * TI's reset values and R/W masks of sheet 160/159 mmc_sscfg
     * (ti-k3-sdhci-phy-j784s4.c.inc); unset, the window resets to 0 and
     * stores whole words (the AM64x series' behaviour).
     */
    char *ti_regs;
    const struct TIK3SdhciPhyReg *table;
    bool has_dll;               /* the table's PHY has DLL and CALIO */
    /* IO calibration and DLL lock in virtual time */
    bool iomux_gating;
    uint32_t calib_ns;
    uint32_t dll_lock_ns;
    bool cal_running;
    int64_t cal_start;
    int64_t dll_start;
    /* link "sdhci" (J784S4): the host the SS configures */
    struct SDHCIState *sdhci;
    /* link "cqhci" (J784S4): the host's CQHCI registers (ti-k3-regstub) */
    struct TIK3RegStubState *cqhci;
};

typedef struct TIK3SdhciPhyReg {
    uint16_t off;
    uint32_t reset, rw;
    const char *name;
} TIK3SdhciPhyReg;

#endif
