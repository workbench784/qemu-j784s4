/*
 * TI J784S4 DSS_DSI (Cadence DSI TX + TI wrapper) and DPHY_TX models.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_TI_J784S4_DSI_H
#define HW_DISPLAY_TI_J784S4_DSI_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_J784S4_DSI "ti-j784s4-dsi"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DsiState, TI_J784S4_DSI)

#define TYPE_TI_J784S4_DPHY_TX "ti-j784s4-dphy-tx"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DphyTxState, TI_J784S4_DPHY_TX)

/* DSI register file: 0x000-0x244 of the 1 MiB window (TRM 12.6.4). */
#define TI_DSI_REG_WORDS        (0x248 / 4)
#define TI_DSI_WINDOW           0x100000
/* TI wrapper (DSI_REVISION ... DSI_0_ASF_STATUS), 0x100 bytes. */
#define TI_DSI_WRAP_REG_WORDS   (0x14 / 4)
#define TI_DSI_WRAP_WINDOW      0x100
/*
 * DSI sysbus IRQ outputs (appendix 002, DSS_DSIn): DSI_0_FUNC_INTR_OUT_0 and
 * the ASF's DSI_0_SAFETY_ERROR_FATAL / _NONFATAL_INTR_OUT_0.
 */
#define TI_DSI_IRQ_FUNC         0
#define TI_DSI_IRQ_FATAL        1
#define TI_DSI_IRQ_NONFATAL     2

/* DPHY_TX: one 4 KiB window. */
#define TI_DPHY_TX_REG_WORDS    (0x1000 / 4)
#define TI_DPHY_TX_WINDOW       0x1000

struct TIJ784S4DphyTxState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[TI_DPHY_TX_REG_WORDS];
    /* DPHY_REF_CLK rate (property "pll-ref-hz") */
    uint32_t pll_ref_hz;
    /* Lock timer; virtual times the start-up machine and the PLL started */
    QEMUTimer *timer;
    int64_t ssm_start_ns;       /* -1: start-up state machine stopped */
    int64_t pll_start_ns;       /* -1: PLL off or divider set invalid */
    uint32_t pll_cfg;           /* divider set the PLL started with */

    /* The DSI on the PPI: told when lock or ready changes. */
    void (*notify)(void *opaque);
    void *notify_opaque;
    /*
     * CTRL_MMR0 DPHY_TXn_CTRL LANE_FUNC_SEL as it is now (0 DSI, 1 CSI_TX_IF,
     * 2-3 reserved); NULL: the DSI owns the PPI.
     */
    uint32_t (*ppi_sel)(void *opaque);
    void *ppi_sel_opaque;
};

struct TIJ784S4DsiState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion wrap;
    qemu_irq irq;
    qemu_irq irq_fatal;
    qemu_irq irq_nonfatal;
    uint32_t regs[TI_DSI_REG_WORDS];
    uint32_t wrap_regs[TI_DSI_WRAP_REG_WORDS];
    /* MCTL_MAIN_STS as last sampled, for the edge detection of 12.6.4.7.4.1 */
    uint32_t main_sts_q;
    /* CMD_NAT of the direct command in flight (DIRECT_CMD_STS bit 0) */
    uint32_t direct_cmd_nat;

    TIJ784S4DphyTxState *dphy;
};

/* True when the DPHY_TX PLL reads PLL_LOCK = 1 (WIZ PLL_CTRL bit 31). */
bool ti_j784s4_dphy_tx_pll_locked(TIJ784S4DphyTxState *s);

/* True when LANE_FUNC_SEL hands the PHY's PPI to its DSI (value 0). */
bool ti_j784s4_dphy_tx_ppi_is_dsi(TIJ784S4DphyTxState *s);

/* LANE_FUNC_SEL was written: the DSI re-reads its lock and ready. */
void ti_j784s4_dphy_tx_ppi_changed(TIJ784S4DphyTxState *s);

#endif
