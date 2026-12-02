/*
 * TI J784S4 ATL0: Audio Tracking Logic (TRM SPRUJ52E 12.5.1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_J784S4_ATL_H
#define HW_MISC_TI_J784S4_ATL_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_ATL "ti-j784s4-atl"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4AtlState, TI_J784S4_ATL)

#define TI_ATL_INSTANCES    4
#define TI_ATL_PORTS        16      /* atl_io_port_aws/bws[0..15] */
#define TI_ATL_MMIO_SIZE    0x400   /* ATL0_REG, TRM Table 2-1 */

typedef struct TIJ784S4AtlInst {
    uint32_t ppmr;
    uint32_t atlcr;
    uint32_t swen;
    uint32_t bwsmux;
    uint32_t awsmux;
    uint32_t pclkmux;
    uint32_t bbsr;
    int64_t aws_ns;             /* last selected AWS rising edge, -1 none */
} TIJ784S4AtlInst;

struct TIJ784S4AtlState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    Clock *atclk[TI_ATL_INSTANCES];
    TIJ784S4AtlInst inst[TI_ATL_INSTANCES];
    bool aws[TI_ATL_PORTS];
    bool bws[TI_ATL_PORTS];

    uint64_t vbus_clk_hz;       /* property "vbus-clk-hz" */
    uint64_t atl_clk_hz;        /* property "atl-clk-hz" */
};

#endif
