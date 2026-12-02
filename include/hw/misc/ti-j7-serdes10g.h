/*
 * TI J7 SERDES 10G: WIZ wrapper and Cadence Torrent PHY in one window
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_J7_SERDES10G_H
#define HW_MISC_TI_J7_SERDES10G_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/misc/ti-k3-ctrlmmr.h"

#define TYPE_TI_J7_SERDES10G "ti-j7-serdes10g"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7Serdes10GState, TI_J7_SERDES10G)

/* The window: Torrent CDBs, the WIZ at 0x400-0x4ff (ti,j721e-serdes-10g). */
#define TI_J7_SERDES10G_SIZE        0x10000
/* MMIO 1: the DPTX PHY registers Torrent drives for DP (SERDES4 only). */
#define TI_J7_SERDES10G_DPTX_SIZE   0x40

struct TIJ7Serdes10GState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion dptx_iomem;
    qemu_irq irq;
    /* The window as 16-bit registers at 2-byte stride. */
    uint16_t regs[TI_J7_SERDES10G_SIZE / 2];
    uint32_t dptx[TI_J7_SERDES10G_DPTX_SIZE / 4];
    /* Offsets (16-bit index, then DPTX words) logged as stored only. */
    unsigned long *logged;

    /* State change monitor: PHY lanes asked to run, their timeouts (ns) */
    uint8_t lane_req;
    int64_t lane_deadline[4];
    QEMUTimer *monitor;
    /* Test input "test-lane-stall": PHY lanes that never power up */
    uint8_t test_lane_stall;
    /* PMA lane isolation: tx_td written to PHY_PMA_ISO_DATA (20 bits) */
    uint32_t pma_iso_td[4];
    /* PMA lane isolation: the xcvr_power_state_req the lane last took */
    uint8_t pma_pwrst[4];
    /* Refclk detect: when its result is valid (ns, -1: none started) */
    int64_t refclk_det_done;
    uint8_t refclk_det_found;
    /* PMA isolation receiver detection: tx_rcv_detect_en rose (ns, -1) */
    int64_t rcvdet_start[4];
    /* Board: SERDES external reference clock rate (Hz) */
    uint32_t ext_refclk_hz;

    /* ti_j7_serdes10g_next_reset_warm(): the next reset keeps it all */
    bool warm_next;

    uint32_t index;     /* SERDES number, for trace and log lines */
    /* CTRL_MMR0 holding SERDESn_LNm_CTRL at ln_ctrl + 4 m (may be NULL) */
    TIK3CtrlMmrState *ctrl_mmr;
    uint32_t ln_ctrl;
};

/*
 * Whether this SERDES drives the CPSW9G's Q/SGMII lane @enet (1-8) by its
 * lane function selects; *locked: its PLL locked and that lane running.
 */
bool ti_j7_serdes10g_enet_lane(TIJ7Serdes10GState *s, unsigned enet,
                               bool *locked);

/* Whether a lane of this SERDES carries PCIe @pcie and its PLL is locked. */
bool ti_j7_serdes10g_pcie_pll(TIJ7Serdes10GState *s, unsigned pcie);

/*
 * The next reset of the device is a warm one of the SoC (TRM SPRUJ52E
 * 5.3.7.3 step 1e: MCU_RESETz does not reset the SERDES): it leaves the
 * SERDES as it is. _cold() withdraws it (MCU_PORz while one is pending).
 */
void ti_j7_serdes10g_next_reset_warm(TIJ7Serdes10GState *s);
void ti_j7_serdes10g_next_reset_cold(TIJ7Serdes10GState *s);

#endif
