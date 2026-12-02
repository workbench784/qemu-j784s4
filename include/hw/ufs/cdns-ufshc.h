/*
 * Cadence UFS host controller (UFSHCI 2.1) and TI's J721E-family UFS
 * subsystem wrapper, as on TI's J784S4 (UFS0)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_UFS_CDNS_UFSHC_H
#define HW_UFS_CDNS_UFSHC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_CDNS_UFSHC "cdns-ufshc"
OBJECT_DECLARE_SIMPLE_TYPE(CdnsUfshcState, CDNS_UFSHC)

#define TYPE_TI_J721E_UFS_SS "ti-j721e-ufs-ss"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ721EUfsSsState, TI_J721E_UFS_SS)

#define CDNS_UFSHC_MMIO_SIZE    0x10000
#define CDNS_UFSHC_HCI_WORDS    (0x200 / 4)     /* 0x000-0x1FC */
#define CDNS_UFSHC_CRYPTO_WORDS (0x100 / 4)     /* 0x500-0x5FC */
#define CDNS_UFSHC_ASF_WORDS    (0x60 / 4)      /* 0x1000-0x105C */
#define CDNS_UFSHC_MPHY_WORDS   (0x94 / 4)      /* 0x1100-0x1190 */
#define CDNS_UFSHC_DME_ATTRS    64

struct CdnsUfshcState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;               /* UFS0_UFS_INTR_OUT_0 */
    qemu_irq asf_irq[2];        /* [0] nonfatal, [1] fatal */
    QEMUTimer *hce_timer;

    uint32_t hci[CDNS_UFSHC_HCI_WORDS];
    uint32_t crypto[CDNS_UFSHC_CRYPTO_WORDS];
    uint32_t asf[CDNS_UFSHC_ASF_WORDS];
    uint32_t mphy[CDNS_UFSHC_MPHY_WORDS];

    /* local DME attributes written by DME_SET: (attr << 16 | sel), value */
    uint32_t dme_key[CDNS_UFSHC_DME_ATTRS];
    uint32_t dme_val[CDNS_UFSHC_DME_ATTRS];
    uint32_t dme_used;
    bool hce_pending;
    bool link_up;
};

struct TIJ721EUfsSsState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq rst_n_pcs;         /* UFS0_RSTn to the device */
    uint32_t ctrl;
};

#endif
