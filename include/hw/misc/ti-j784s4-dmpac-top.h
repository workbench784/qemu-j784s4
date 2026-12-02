/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 DMPAC0 top registers (DMPAC_REGS_CFG_IP_MMRS) and the engine
 * enables they hold. See hw/misc/ti-j784s4-dmpac-top.c.
 */
#ifndef HW_MISC_TI_J784S4_DMPAC_TOP_H
#define HW_MISC_TI_J784S4_DMPAC_TOP_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_DMPAC_TOP "ti-j784s4-dmpac-top"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DmpacTop, TI_J784S4_DMPAC_TOP)

#define TI_J784S4_DMPAC_TOP_SIZE    0x400   /* firewall 5985's region */

/* The HTS lines passed through to the engines ("hts" in, "engine" out). */
enum {
    TI_J784S4_DMPAC_TOP_DOF_START,          /* DOF "hts-start" */
    TI_J784S4_DMPAC_TOP_DOF_TSTART,         /* DOF "hts-tstart" */
    TI_J784S4_DMPAC_TOP_SDE_INIT,           /* SDE "hts-init" */
    TI_J784S4_DMPAC_TOP_SDE_TSTART,         /* SDE "hts-tstart" */
    TI_J784S4_DMPAC_TOP_NLINES,
};

struct TIJ784S4DmpacTop {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq engine[TI_J784S4_DMPAC_TOP_NLINES];

    uint32_t enable;        /* ENABLE: DMPAC_EN 0, DOF_EN 1, SDE_EN 2 */
    uint32_t cg_override;   /* CG_ENABLE_OVERRIDE */
};

#endif /* HW_MISC_TI_J784S4_DMPAC_TOP_H */
