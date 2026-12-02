/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 SERDES 10G: WIZ wrapper and Cadence Torrent PHY in one window
 *
 * One 64 KiB window per SERDES (J784S4: SERDES0/1/2/4 at 0x05060000,
 * 0x05070000, 0x05020000, 0x05050000; TRM SPRUJ52E 12.2.5, register sheet
 * 251 WIZ16B8M4CT3, whose names and offsets are Cadence Torrent's). TI's
 * phy-j721e-wiz.c maps the window as 32-bit registers and uses the WIZ
 * block at 0x400-0x5ff; phy-cadence-torrent.c maps it with block shift 0
 * and register shift 1, so its 16-bit registers sit at a 2-byte stride
 * (common CDB 0x0000, TX lanes 0x4000 + 0x400 n, RX lanes 0x8000 +
 * 0x400 n, PCS common 0xc000, PCS lanes 0xd000 + 0x200 n, PMA common
 * 0xe000, PMA lanes 0xf000 + 0x200 n); ti-linux-kernel 11.02.18.
 *
 * Registers: 16-bit storage, a 32-bit access covers two (little-endian).
 * Every register the sheet lists has its reset, its R/W bits writable and
 * its R bits kept (ti-j7-serdes10g-regs.c.inc, generated); others are plain storage.
 *
 * Behaviour (sheet 251 field texts, TRM 12.2.5, TI's drivers):
 * - WIZ SERDES_CTRL POR_EN holds the SERDES in reset: its registers (all
 *   but the WIZ) and the PMA lanes' tx_td and power states return to
 *   their resets and accesses are ignored.
 * - phy_reset_n is WIZ SERDES_RST PHY_RESET_N, or PHY_ISO_CMN_CTRL bit 0
 *   with PHY/PMA common isolation (PHY_PMA_ISOLATION_CTRL); the PMA's
 *   cmn_reset_n follows it, or PHY_PMA_ISO_CMN_CTRL bit 0 in PMA
 *   isolation. PHY_PMA_CMN_CTRL1 cmn_ready and cmn_refclk_active follow.
 * - PLL n is enabled by the PHY (PLL0 always, PLL1 when PHY_PLL_CFG bit 1
 *   configures both) unless PHY_PMA_PLL_RAW_CTRL bit n forces it off, or
 *   by ISO_PLL_CTRL0 in PMA isolation; PHY_PMA_CMN_CTRL2 shows ready,
 *   clk_en_ack, locked, else disabled. Lock is immediate.
 * - A lane runs when the PMA does and its WIZ LANECTLn P_ENABLE or
 *   P_FORCE_ENABLE is set: PCS PHY_PCS_ISO_LINK_CTRL pipe_phy_status goes
 *   low (the PCIe/USB phy_on poll), PMA xcvr_psm_ready and
 *   xcvr_pll_clk_en_ack rise; in PMA lane isolation the power state,
 *   clock enable and receiver detect acks follow their requests.
 * - WIZ LANESTSn shows the CTRL_MMR0 lane function select (TRM table
 *   12-196 names the interface; logged when the lane is enabled) and the
 *   base lane of a link.
 * - PHY_INTERRUPT_STS event bits clear on read and, written to 1, raise
 *   the lane's WIZ PHY_PWR_TIMEOUT raw status; the WIZ interrupt (raw
 *   W1TS, status W1TC, enable set/clear) drives the ESM0 level input.
 * - External refclk detect (PHY_REFCLK_DET_ISO_CTRL): valid after the
 *   start delay, measurement interval and end delay of
 *   PHY_REFCLK_DET_OP_DELAY / _INTERVAL (APB cycles), detected when the
 *   refclk cycles counted in the interval (board rate "ext-refclk-hz")
 *   lie within PHY_REFCLK_DET_THRES_LOW..HIGH; power island overrides
 *   acknowledge their requests; near-end serial loopback gives CDR lock
 *   and signal detect.
 * - A lane's PLL clock comes from the PLL its XCVR_DIAG_PLLDRC_CTRL clock
 *   select names for the lane's standard mode (WIZ LANECTLn
 *   STANDARD_MODE, PHY_PMA_ISO_LINK_MODE bits 5:4 in PMA isolation).
 * - PMA isolation receiver detection is done TX_RCVDET_ST_TMR cycles of
 *   the digital refclk (refclk / SERDES_TOP_CTRL PMA_CMN_REFCLK_DIG_DIV)
 *   after tx_rcv_detect_en rises; WIZ LANALIGNn shows the 8B10B
 *   alignment (Pn_ALIGN) of a lane that receives in serial loopback.
 * - Isolation data path in near-end loopback: PHY macro isolation sends
 *   the PCS ISO Tx data with pipe_l*_powerdown at P0, PMA isolation the
 *   PHY_PMA_ISO_DATA tx_td once the lane took the power state A0 with its
 *   PLL clock enabled; the reset power states send nothing.
 * - The PMA power state controller: a lane's transmitter sends in its
 *   power state (A0 out of isolation and for PIPE P0, the state the PMA
 *   took in PMA isolation) only with that state's TX_PSC serializer and
 *   driver enables; its receiver locks and returns data only with RX_PSC
 *   RX enable and detects the signal only with RX signal detect enable.
 * - MMIO 1, the DPTX PHY registers (SERDES4: 0x0a030a00, 64 bytes): the
 *   PLL clock enable and power state acks follow their requests and
 *   PMA_CMN_READY is phy_reset_n (Torrent's DP path).
 * - WIZ SERDES_RST: PLL0_REFCLK_SEL, REFCLK_TERM_DIS, REFCLK_DIG_SEL and
 *   PLL1_REFCLK_SEL keep their values while the register's PHY_RESET_N is
 *   1 ("write protected"); SERDES_TYPEC LN10_SWAP / LN23_SWAP likewise
 *   while P_ENABLE of lane 0 or 1 / 2 or 3 is set, and a swap makes "all
 *   control for lane 0 apply to lane 1 and vice versa": lane n then
 *   carries the peripheral CTRL_MMR0 selects for the other lane of its
 *   pair (LANESTSn IP_SEL), as TI's Linux uses it for USB3.
 * - The state change monitor (PHY_STATE_CHG_TIMEOUT, PHY_INTERRUPT_STS
 *   bit 15): a lane whose power-up does not complete within the timeout
 *   sets PHY_INTERRUPT_STS bit 0 and the lane's WIZ PHY_PWR_TIMEOUT raw
 *   status. A power-up only hangs with the test input "test-lane-stall"
 *   (QOM, bit n: PHY lane n never completes a power state change).
 * - The LPSC's module reset (the SoC wires the PSC's "lpsc-rst" pulse to
 *   a device reset): every WIZ and PHY register back to its reset.
 * - A reset announced by ti_j7_serdes10g_next_reset_warm() (the J784S4's
 *   MCU_RESETz-class warm resets: TRM SPRUJ52E 5.3.7.3 step 1e lists the
 *   SERDES among the blocks MCU_RESETz does not reset) leaves the SERDES
 *   as it is: every WIZ, PHY, PCS, PMA and DPTX register, the lanes, the
 *   PLL lock, the state change monitor and a refclk or receiver detection
 *   under way. ti_j7_serdes10g_next_reset_cold() withdraws it (MCU_PORz).
 * - The CPSW9G's Q/SGMII lanes (ti_j7_serdes10g_enet_lane(), which the
 *   SoC asks for each port's CPSGMII STATUS LOCK): a lane whose function
 *   select names Q/SGMII lane k is locked while it runs and PLL0 or PLL1
 *   is locked, so ETHFW's "SERDES PLL is not locked" check passes once
 *   TI's sequence (csl_serdes3.c CSL_serdesLaneEnable()) has run.
 * Not modelled (stored, -d unimp once per offset): PLL dividers, rates,
 * spread spectrum, equalisation and calibration values, MAC clock
 * dividers, PIPE power states from the controllers, any
 * serial data path; status of those reads its reset.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitmap.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j7-serdes10g.h"
#include "hw/misc/ti-k3-ctrlmmr.h"
#include "trace.h"

/* WIZ wrapper registers (sheet 251 WIZ_CONFIG, 0x400-0x5ff) */
#define WIZ_BASE                0x400
#define WIZ_END                 0x600
#define WIZ_MOD_VER             0x400
#define WIZ_SERDES_CTRL         0x404
#define WIZ_POR_EN              (1u << 31)
#define WIZ_SERDES_TOP_CTRL     0x408
#define WIZ_REFCLK_DIG_DIV_SHIFT 26         /* 27:26: divide by 1, 2, 4, 8 */
#define WIZ_SERDES_RST          0x40c
#define WIZ_PHY_RESET_N         (1u << 31)
/* 29:28, 27, 25:24, 23:22: "write protected when ... phy_reset_n is a '1'" */
#define WIZ_RST_PROTECTED       0x3bc00000u
#define WIZ_SERDES_TYPEC        0x410
#define WIZ_LN23_SWAP           (1u << 31)
#define WIZ_LN10_SWAP           (1u << 30)
#define WIZ_LANECTL(n)          (0x480 + 0x40 * (n))
#define WIZ_P_ENABLE            (1u << 31)  /* AND'd with IPx_LNy_reset_n */
#define WIZ_P_FORCE_ENABLE      (1u << 30)  /* OR'd with IPx_LNy_reset_n */
#define WIZ_P_ALIGN             (1u << 29)  /* align RAW to 8B10B commas */
#define WIZ_P_STD_MODE_SHIFT    24          /* 25:24 standard mode */
#define WIZ_LANALIGN(n)         (0x488 + 0x40 * (n))
#define WIZ_ALIGN_RX_DETECT     (1u << 8)   /* 5:0 ALIGN_RX_DELAY: 0 */
#define WIZ_LANESTS(n)          (0x48c + 0x40 * (n))
#define WIZ_LANESTS_IP_SEL_SHIFT 4
#define WIZ_LANESTS_MASTER      (1u << 1)
#define WIZ_LANES               4

/* PHY PCS common (0xc000) and lanes (0xd000 + 0x200 n), 16-bit offsets */
#define PHY_PIPE_CMN_CTRL1      0xc000
#define PHY_ISO_CMN_CTRL        0xc010
#define PHY_ISO_RESET_N         (1u << 0)
#define PHY_ISO_REFCLK_PWRDN    (1u << 4)
#define PHY_ISO_REFCLK_REQD     (1u << 12)
#define PHY_PLL_CFG             0xc01c
#define PHY_PLL_CFG_BOTH        (1u << 1)   /* 0: PLL1 disabled */
#define PHY_AUTO_CFG_SPDUP      0xc01e
#define SPDUP_EN                (1u << 1)
#define SPDUP_DONE              (1u << 3)
#define PHY_STATE_CHG_TIMEOUT   0xc014      /* bits 19:4 of the cycle count */
#define PHY_REFCLK_DET_THRES_LO 0xc020
#define PHY_REFCLK_DET_THRES_HI 0xc022
#define PHY_REFCLK_DET_INTERVAL 0xc024      /* APB cycles counted */
#define PHY_REFCLK_DET_OP_DELAY 0xc026      /* 15:8 end, 7:0 start delay */
#define PHY_REFCLK_DET_ISO_CTRL 0xc028
#define REFCLK_DET_START        (1u << 0)
#define REFCLK_DET_VALID        (1u << 8)
#define REFCLK_DET_DETECTED     (1u << 9)
#define PCS_LANE(n)             (0xd000 + 0x200 * (n))
#define PHY_PCS_ISO_LINK_CTRL(n)    (PCS_LANE(n) + 0x16)
#define ISO_LINK_PHY_STATUS     (1u << 1)
#define ISO_LINK_POWERDOWN      (0x7u << 4) /* pipe_l*_powerdown, reset 2 */
#define PIPE_POWERDOWN_P0       (0u << 4)
#define PHY_PIPE_LANE_DSBL      0xc00a      /* bit n: PIPE lane n off */
#define PHY_PIPE_ISO_TX_CTRL(n) (PCS_LANE(n) + 0x0)
#define ISO_TX_DATA_K           (0xfu << 12)
#define ISO_TX_ELEC_IDLE        (1u << 4)
#define PHY_PCS_ISO_TX_DATA(n)  (PCS_LANE(n) + 0xc)   /* lo; hi at + 2 */
#define PHY_PCS_ISO_RX_CTRL(n)  (PCS_LANE(n) + 0x10)
#define ISO_RX_DATA_K           (0xfu << 12)
#define ISO_RX_VALID            (1u << 5)
#define ISO_RX_ELEC_IDLE        (1u << 4)
#define ISO_RX_ALIGN_DETECT     (1u << 3)
#define ISO_RX_STATUS           0x7u
#define PHY_PCS_ISO_LINK_RESET_N(n) (PCS_LANE(n) + 0x16) /* bit 0 */
#define PHY_PCS_ISO_RX_DATA(n)  (PCS_LANE(n) + 0x1c)   /* lo; hi at + 2 */
#define PHY_INTERRUPT_STS(n)    (PCS_LANE(n) + 0x24)
#define INT_STS_EVENTS          0x3u        /* power state, data rate */
#define INT_STS_PWR             (1u << 0)
#define INT_STS_RATE            (1u << 1)
#define INT_STS_MON_EN          (1u << 15)
/*
 * HW-VERIFY(serdes): one APB clock cycle of the state change monitor is 5 ns (200 MHz), so the reset PHY_STATE_CHG_TIMEOUT 30D4h is 1 ms; TI: sheet 250 C014h: at the highest APB clock the field reaches 5.2 ms at most and its reset value means 1 ms, the SERDES APB clock rate on the J784S4 silent; check: not checkable by register access alone (needs a lane whose power state change hangs); read the WIZ APB clock rate from TI's clock tree for SERDES_10G0 (TISCI device 404) instead
 */
#define STATE_CHG_CYCLE_NS      5
#define APB_CYCLE_NS            STATE_CHG_CYCLE_NS
#define APB_HZ                  (NANOSECONDS_PER_SECOND / APB_CYCLE_NS)

/* PMA common (0xe000) and lanes (0xf000 + 0x200 n) */
/* HW-VERIFY(serdes): the J784S4's 10G SERDES (SERDES0, 1, 2, 4) is Cadence Torrent behind TI's WIZ wrapper, not Sierra: 16-bit registers at a 2-byte stride with the PCS common block at C000h and the PMA common block at E000h; TI: workbook sheet 251 lists Torrent's register names and offsets and TI's dts binds ti,j784s4-wiz-10g with a cdns,torrent-phy child, while docs/parts-to-provide.md calls the PHY Sierra; check: Linux on the EVM: dmesg | grep -i torrent shows cdns-torrent-phy bound at 5060000.serdes, and devmem2 0x0506E000 h reads PHY_PMA_CMN_CTRL1 with bit 0 (cmn_ready) set once PCIe1 is up */
#define PHY_PMA_CMN_CTRL1       0xe000
#define PHY_PMA_CMN_READY       (1u << 0)
#define PHY_PMA_REFCLK_ACTIVE   (1u << 4)
#define PHY_PMA_SUSPEND_ACK     (1u << 5)
#define PHY_PMA_CMN_CTRL2       0xe002
#define CMN_CTRL2_PLL_READY(n)      (1u << (n))
#define CMN_CTRL2_PLL_DISABLED(n)   (1u << (2 + (n)))
#define CMN_CTRL2_PLL_CLK_EN_ACK(n) (1u << (4 + (n)))
#define CMN_CTRL2_PLL_LOCKED(n)     (1u << (6 + (n)))
#define CMN_CTRL2_STATUS        0xff
#define PHY_PMA_PLL_RAW_CTRL    0xe006      /* cmn_pll0_en/pll1_en, bits 1:0 */
#define PHY_PMA_ISO_CMN_CTRL    0xe008
#define PMA_ISO_CMN_RESET_N     (1u << 0)
#define PMA_ISO_SUSPEND_REQ     (1u << 2)
#define PMA_ISO_CLK_STOP_REQ    (1u << 6)
#define PMA_ISO_CLK_STOP_ACK    (1u << 7)
#define PHY_PMA_ISO_PLL_CTRL0   0xe00a      /* pll en 1:0, clk_en 3:2 */
#define PHY_PMA_ISOLATION_CTRL  0xe01e
#define ISOLATION_EN            (1u << 15)
#define ISOLATION_CMN_EN        (1u << 14)
#define ISOLATION_PMA_MODE      (1u << 12)  /* 0: PHY macro isolation */
#define PMA_LANE(n)             (0xf000 + 0x200 * (n))
#define PHY_PMA_XCVR_CTRL(n)    (PMA_LANE(n) + 0x0)
#define XCVR_CDR_LOCKED         (1u << 4)
#define XCVR_BIST_STATUS        (0xfu << 1) /* bist sync/err/status, cdr */
#define PHY_PMA_XCVR_LPBK(n)    (PMA_LANE(n) + 0x2)
#define LPBK_SERIAL_EN          (1u << 0)
#define PHY_PMA_ISO_XCVR_CTRL(n)    (PMA_LANE(n) + 0x6)
#define XCVR_SIGNAL_DETECT      (1u << 3)
#define XCVR_LFPS_DETECT        (1u << 4)
#define XCVR_PLL_CLK_EN         (1u << 7)
#define XCVR_RCV_DETECT_EN      (1u << 9)
#define XCVR_RCV_DETECT_DONE    (1u << 10)
#define XCVR_RCV_DETECTED       (1u << 11)
#define XCVR_PLL_CLK_EN_ACK     (1u << 15)
#define PHY_PMA_ISO_PWRST_CTRL(n)   (PMA_LANE(n) + 0x16)
#define PWRST_REQ               0x3fu
#define PWRST_A0                0x01u   /* Torrent driver POWERSTATE_A0 */
#define PWRST_ACK_SHIFT         8
#define PHY_PMA_ISO_LINK_MODE(n)    (PMA_LANE(n) + 0x14)
#define ISO_LINK_STD_MODE_SHIFT 4           /* xcvr_standard_mode 5:4 */
#define ISO_LINK_TX_RESET_N     (1u << 15)
#define ISO_LINK_RX_RESET_N     (1u << 14)
#define PHY_PMA_ISO_DATA(n)     (PMA_LANE(n) + 0x1c)   /* lo; hi at + 2 */
#define PMA_ISO_DATA_HI_MASK    0xfu        /* rx_rd / tx_td 19:16 */
#define PHY_PMA_PSM_STATE_HI(n) (PMA_LANE(n) + 0x22)
#define PSM_READY               (1u << 12)
/*
 * PMA power state controller, per lane (TX lanes 0x4000 + 0x400 n, RX
 * lanes 0x8000 + 0x400 n; Torrent TX_PSC_A0-A3 0x100-0x103, RX_PSC_A0-A3
 * 0x0-0x3, register shift 1): which circuits run in power state A0-A3.
 */
#define TX_PSC(n, st)           (0x4200 + 0x400 * (n) + 2 * (st))
#define TX_PSC_SER_EN           (1u << 0)   /* "TX serializer enable" */
#define TX_PSC_DRV_EN           (1u << 4)   /* "TX driver enable" */
#define RX_PSC(n, st)           (0x8000 + 0x400 * (n) + 2 * (st))
/* TX lane: PLL clock select per standard mode m in bits 3+4m:2+4m */
#define XCVR_DIAG_PLLDRC_CTRL(n)    (0x41ca + 0x400 * (n))
#define TX_RCVDET_ST_TMR(n)     (0x4246 + 0x400 * (n))
#define RX_PSC_RX_EN            (1u << 0)   /* CDRLF, sampler, deserializer */
#define RX_PSC_SD_EN            (1u << 8)   /* "RX signal detect enable" */
/* RX lane n RX_CDRLF_CNFG2 (0x8102 + 0x400 n) bit 13: fphl_locked */
#define RX_CDRLF_CNFG2(n)       (0x8102 + 0x400 * (n))
#define CDRLF_FPHL_LOCKED       (1u << 13)
/* Power island override words (common CDB) */
#define CMN_CDIAG_CDB_PWRI      0x0082
#define CMN_CDIAG_XCVRC_PWRI    0x008e
#define PWRI_IN_OVRD_EN         (1u << 15)
#define PWRI_SUSPEND_REQ        (1u << 11)
#define PWRI_SUSPEND_ACK        (1u << 10)
#define PWRI_RECOVER_REQ        (1u << 9)
#define PWRI_RECOVER_ACK        (1u << 8)

/* DPTX PHY registers (32-bit, the eDP's DSS_EDP_V2A_CORE_VP_REGS_APB). */
#define DPTX_AUX_CONFIG         0x00
#define DPTX_AUX_CONFIG_RESET   0x0d0e0331
#define DPTX_PLLCLK_EN          0x24
#define DPTX_PLLCLK_EN_ACK      0x28
#define DPTX_POWER_STATE_REQ    0x2c
#define DPTX_POWER_STATE_ACK    0x30
#define DPTX_PMA_CMN_READY      0x34

#define REG_NUM                 (TI_J7_SERDES10G_SIZE / 2)
#define DPTX_REG_NUM            (TI_J7_SERDES10G_DPTX_SIZE / 4)

/*
 * TI's sheet 251 (WIZ16B8M4CT3) per 16-bit register: reset, R/W bits,
 * W1TS and W1TC bits; the "_j" lane rows for lanes 0-3 (TX/RX lane stride
 * 0x400, PCS and PMA lanes 0x200, phy-cadence-torrent.c l.40-57). R and
 * reserved bits keep their reset or the model's value. Offsets the sheet
 * doesn't list (Torrent registers TI's driver writes that the public
 * sheet leaves out) are plain storage.
 */
typedef struct {
    uint16_t offset, reset, rw, w1ts, w1tc;
} Serdes10GReg;

static const Serdes10GReg serdes10g_regs[] = {
#include "ti-j7-serdes10g-regs.c.inc"
};

/* index + 1 into serdes10g_regs per 16-bit register, 0 if not listed */
static uint16_t serdes10g_idx[REG_NUM];

static const Serdes10GReg *serdes10g_reg(hwaddr offset)
{
    unsigned i = serdes10g_idx[offset / 2];

    return i ? &serdes10g_regs[i - 1] : NULL;
}

/*
 * TRM SPRUJ52E table 12-196: the interface each IP select (CTRL_MMR0
 * SERDESn_LNm_CTRL LANE_FUNC_SEL) puts on a lane; NULL for "-". PCIe,
 * Hyperlink and eDP links can span lanes (multi-lane), the others are one
 * lane per link.
 */
typedef struct {
    const char *name;
    bool multi;
    uint8_t enet;       /* the CPSW9G Q/SGMII lane (1-8) it drives, 0 none */
} Serdes10GIf;

#define IF_(n, m) { n, m, 0 }
#define IF_NONE   { NULL, false, 0 }
/*
 * A CPSW9G Q/SGMII lane: CTRL_MMR0 SERDESn_LNm_CTRL LANE_FUNC_SEL texts
 * (sheet 76) name "Enet Switch Q/SGMII Lane k" for each; table 12-196
 * calls SERDES1 lanes 2-3 IP1 and SERDES2 lanes 2-3 IP2
 * "XFI/USXGMII/QSGMII/SGMII", which the CTRL_MMR0 texts (and TI's
 * ti-serdes.h J784S4_SERDES1_LANE2_QSGMII_LANE1 ...) make lanes 1 and 2.
 */
#define IF_E(n, k) { n, false, k }
static const Serdes10GIf serdes10g_if[5][WIZ_LANES][4] = {
    [0] = {
        { IF_NONE, IF_("PCIe1 lane 0", 1), IF_NONE, IF_("Hyperlink lane 0", 1) },
        { IF_NONE, IF_("PCIe1 lane 1", 1), IF_NONE, IF_("Hyperlink lane 1", 1) },
        { IF_("PCIe3 lane 0", 1), IF_("PCIe1 lane 2", 1), IF_NONE,
          IF_("Hyperlink lane 2", 1) },
        { IF_("PCIe3 lane 1", 1), IF_("PCIe1 lane 3", 1), IF_("USB3_0", 0),
          IF_("Hyperlink lane 3", 1) },
    },
    [1] = {
        { IF_E("Q/SGMII lane 3", 3), IF_("PCIe0 lane 0", 1), IF_NONE, IF_NONE },
        { IF_E("Q/SGMII lane 4", 4), IF_("PCIe0 lane 1", 1), IF_NONE, IF_NONE },
        { IF_E("XFI/USXGMII/QSGMII/SGMII", 1), IF_("PCIe0 lane 2", 1),
          IF_("PCIe2 lane 0", 1), IF_NONE },
        { IF_E("XFI/USXGMII/QSGMII/SGMII", 2), IF_("PCIe0 lane 3", 1),
          IF_("PCIe2 lane 1", 1), IF_NONE },
    },
    [2] = {
        { IF_E("Q/SGMII lane 5", 5), IF_NONE, IF_NONE, IF_NONE },
        { IF_E("Q/SGMII lane 6", 6), IF_NONE, IF_NONE, IF_NONE },
        { IF_E("Q/SGMII lane 7", 7), IF_E("XFI/USXGMII/QSGMII/SGMII", 1),
          IF_NONE, IF_NONE },
        { IF_E("Q/SGMII lane 8", 8), IF_E("XFI/USXGMII/QSGMII/SGMII", 2),
          IF_NONE, IF_NONE },
    },
    [4] = {
        { IF_("eDP lane 0", 1), IF_E("Q/SGMII lane 5", 5), IF_NONE,
          IF_("Hyperlink lane 0", 1) },
        { IF_("eDP lane 1", 1), IF_E("Q/SGMII lane 6", 6), IF_NONE,
          IF_("Hyperlink lane 1", 1) },
        { IF_("eDP lane 2", 1), IF_E("Q/SGMII lane 7", 7), IF_NONE,
          IF_("Hyperlink lane 2", 1) },
        { IF_("eDP lane 3", 1), IF_E("Q/SGMII lane 8", 8), IF_("USB3_0", 0),
          IF_("Hyperlink lane 3", 1) },
    },
};

/* WIZ PHY_PWR_TIMEOUT interrupt, lanes 0-3 (sheet 251 0x440-0x44c). */
#define WIZ_IRQ_RAW             0x440
#define WIZ_IRQ_STATUS          0x444
#define WIZ_IRQ_EN_SET          0x448
#define WIZ_IRQ_EN_CLR          0x44c
#define WIZ_IRQ_MASK            0xf

static void serdes10g_update_irq(TIJ7Serdes10GState *s)
{
    qemu_set_irq(s->irq, s->regs[WIZ_IRQ_RAW / 2] &
                 s->regs[WIZ_IRQ_EN_SET / 2] & WIZ_IRQ_MASK);
}

static uint32_t serdes10g_word(TIJ7Serdes10GState *s, hwaddr offset)
{
    return s->regs[offset / 2] | ((uint32_t)s->regs[offset / 2 + 1] << 16);
}

/* WIZ SERDES_CTRL POR_EN: the SERDES held in reset, its registers off. */
static bool serdes10g_por(TIJ7Serdes10GState *s)
{
    return serdes10g_word(s, WIZ_SERDES_CTRL) & WIZ_POR_EN;
}

/*
 * PHY/PMA isolation (PHY_PMA_ISOLATION_CTRL): with isolation_en and
 * cmn_isolation_en the common isolation registers drive the PHY's (PHY
 * macro mode) or the PMA's (PMA mode) inputs instead of the WIZ and the
 * PHY logic; ln_isolation_en bit n does the same for lane n.
 */
static bool serdes10g_cmn_iso(TIJ7Serdes10GState *s)
{
    uint16_t c = s->regs[PHY_PMA_ISOLATION_CTRL / 2];

    return (c & ISOLATION_EN) && (c & ISOLATION_CMN_EN);
}

static bool serdes10g_pma_cmn_iso(TIJ7Serdes10GState *s)
{
    return serdes10g_cmn_iso(s) &&
           (s->regs[PHY_PMA_ISOLATION_CTRL / 2] & ISOLATION_PMA_MODE);
}

static bool serdes10g_pma_lane_iso(TIJ7Serdes10GState *s, unsigned lane)
{
    uint16_t c = s->regs[PHY_PMA_ISOLATION_CTRL / 2];

    return (c & ISOLATION_EN) && (c & ISOLATION_PMA_MODE) &&
           (c & (1u << lane));
}

/*
 * phy_reset_n as the PHY sees it: WIZ SERDES_RST PHY_RESET_N, or
 * PHY_ISO_CMN_CTRL bit 0 in PHY macro and PMA isolation mode.
 */
static bool serdes10g_phy_reset_n(TIJ7Serdes10GState *s)
{
    if (serdes10g_por(s)) {
        return false;
    }
    if (serdes10g_cmn_iso(s)) {
        return s->regs[PHY_ISO_CMN_CTRL / 2] & PHY_ISO_RESET_N;
    }
    return serdes10g_word(s, WIZ_SERDES_RST) & WIZ_PHY_RESET_N;
}

/* The PMA common's cmn_reset_n: from the PHY, or ISO_CMN_CTRL bit 0. */
static bool serdes10g_cmn_running(TIJ7Serdes10GState *s)
{
    if (serdes10g_por(s)) {
        return false;
    }
    if (serdes10g_pma_cmn_iso(s)) {
        return s->regs[PHY_PMA_ISO_CMN_CTRL / 2] & PMA_ISO_CMN_RESET_N;
    }
    return serdes10g_phy_reset_n(s);
}

/*
 * cmn_plln_en: in PMA isolation ISO_PLL_CTRL0 bit n; else the PHY logic,
 * gated by PHY_PMA_PLL_RAW_CTRL bit n (0 forces it low), which runs PLL0
 * always and PLL1 when PHY_PLL_CFG bit 1 configures both PLLs.
 */
static bool serdes10g_pll_en(TIJ7Serdes10GState *s, unsigned n)
{
    if (serdes10g_pma_cmn_iso(s)) {
        return s->regs[PHY_PMA_ISO_PLL_CTRL0 / 2] & (1u << n);
    }
    if (!(s->regs[PHY_PMA_PLL_RAW_CTRL / 2] & (1u << n))) {
        return false;
    }
    return n == 0 || (s->regs[PHY_PLL_CFG / 2] & PHY_PLL_CFG_BOTH);
}

/* HW-VERIFY(serdes): PHY_PMA_CMN_CTRL1 cmn_ready and PHY_PMA_CMN_CTRL2 PLLn ready, clock enable acknowledge and locked are set in the same instant phy_reset_n is released and the PLL is enabled, whatever the PLL configuration and reference clock; TI: sheet 251 gives the status bits and no lock or ready time (TI Linux phy-cadence-torrent.c polls cmn_ready and the PLL bits with timeouts); check: on the EVM time it with a debug print around the cmn_ready poll in phy-cadence-torrent.c (PCIe1 on SERDES0), or after boot devmem2 0x0506E000 h (bit 0) and devmem2 0x0506E002 h (bits 0, 4, 6 for PLL0): set on a configured SERDES; on hardware they stay clear with a wrong reference clock selection, in the model they still set */
static bool serdes10g_pll_locked(TIJ7Serdes10GState *s, unsigned n)
{
    return serdes10g_cmn_running(s) && serdes10g_pll_en(s, n);
}

/* LANECTLn: P_ENABLE (IPx_LNy_reset_n taken as released) or FORCE. */
/* HW-VERIFY(serdes): a lane runs as soon as WIZ LANECTLn P_ENABLE (bit 31) or P_FORCE_ENABLE (bit 30) is set: the controller's own lane reset IPx_LNy_reset_n, which the sheet combines with P_ENABLE, is taken as always released; TI: sheet 251 LANECTL says P_ENABLE is AND'd with IPx_LNy_reset_n and P_FORCE_ENABLE OR'd with it, without saying when each controller releases its reset; check: U-Boot on the EVM before PCIe is started (PCIe1 still in reset), SERDES0 with PHY_RESET_N set: mw.l 0x05060480 0x80000000 (LANECTL0, over the saved value) and md.w 0x0506D016 1 (PHY_PCS_ISO_LINK_CTRL lane 0): bit 1 (pipe_phy_status) still 1 means the controller's reset gates the lane on hardware, 0 as in the model means it does not */
static bool serdes10g_lane_enabled(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_word(s, WIZ_LANECTL(lane)) &
           (WIZ_P_ENABLE | WIZ_P_FORCE_ENABLE);
}

/*
 * SERDES_TYPEC LN10_SWAP / LN23_SWAP (sheet 250 410h: "will swap the lanes
 * 0 and 1. That is all control for lane 0 will apply to lane 1 and vice
 * versa"): the peripheral side of the pair is exchanged, so lane n carries
 * the interface CTRL_MMR0 selects for the other lane of its pair, while
 * LANECTLn and the PHY's lane n registers stay lane n's. That is how TI's
 * Linux uses it (phy-j721e-wiz.c wiz_phy_reset_deassert() l.1262-1294: for
 * a USB3 link whose lane in the dts is 0 or 2 it sets the swap and goes on
 * driving LANECTL and the Torrent registers of that same lane).
 * HW-VERIFY(serdes): with LN23_SWAP = 1 lane 2 carries the peripheral CTRL_MMR0 SERDESn_LN3_CTRL selects (LANESTS2 P2_IP_SEL shows lane 3's selection) and LANECTL2 and the PHY's lane 2 registers still belong together, likewise LN10_SWAP; TI: sheet 250 410h "all control for lane 2 will apply to lane 3 and vice versa", which side of the WIZ is exchanged silent (TI Linux phy-j721e-wiz.c sets the swap for USB3 on lane 0 or 2 and keeps using that lane's LANECTL and PHY registers); check: U-Boot on the EVM, SERDES0 idle: CTRLMMR_SERDES0_LN2_CTRL (0x00104088) = 1, LN3_CTRL (0x0010408C) = 2, mw.l 0x05060410 0x80000000, md.l 0x0506050C 1 and md.l 0x0506054C 1 (LANESTS2, LANESTS3): bits 5:4 = 2 at LANESTS2 and 1 at LANESTS3 mean the model is right
 */
static unsigned serdes10g_lane_ip(TIJ7Serdes10GState *s, unsigned lane)
{
    uint32_t t = serdes10g_word(s, WIZ_SERDES_TYPEC);

    return (t & (lane < 2 ? WIZ_LN10_SWAP : WIZ_LN23_SWAP)) ? lane ^ 1 : lane;
}

/* PHY lane n is asked to run: the PMA runs and its WIZ lane is enabled */
static bool serdes10g_lane_req(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_cmn_running(s) && serdes10g_lane_enabled(s, lane);
}

/* ... and its power-up completed (always, but for the test input) */
static bool serdes10g_lane_on(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_lane_req(s, lane) &&
           !(s->test_lane_stall & (1u << lane));
}

/*
 * PHY macro isolation of lane n (PHY_PMA_ISOLATION_CTRL isolation_en,
 * ln_isolation_en bit n, mode 0): the PCS lane ISO words drive the lane's
 * PIPE inputs (pipe_tx_data, _data_k, _elec_idle, phy_l*_reset_n).
 */
static bool serdes10g_pcs_lane_iso(TIJ7Serdes10GState *s, unsigned lane)
{
    uint16_t c = s->regs[PHY_PMA_ISOLATION_CTRL / 2];

    return (c & ISOLATION_EN) && !(c & ISOLATION_PMA_MODE) &&
           (c & (1u << lane));
}

/*
 * The lane's xcvr_standard_mode: PHY_PMA_ISO_LINK_MODE bits 5:4 in PMA
 * lane isolation ("Drives xcvr_standard_mode_ln when in PMA isolation
 * mode"), else WIZ LANECTLn STANDARD_MODE (bits 25:24), which TI's Linux
 * sets per lane protocol (phy-j721e-wiz.c wiz_mode_select(): 1 for QSGMII
 * and USXGMII, 0 for DP and the others it leaves alone).
 * HW-VERIFY(serdes): out of isolation a lane's xcvr_standard_mode is its WIZ LANECTLn STANDARD_MODE (bits 25:24) for every lane, PCIe and USB lanes included; TI: sheet 250 480h "Standard Mode specified by Cadence", sheet 251 F014h drives the input only in isolation, whether the PCIe/USB PCS overrides it by the PIPE rate silent; check: U-Boot on the EVM, SERDES0 lane 0 running (PCIe1 not started): mw.w 0x050641CA 0x0008 (XCVR_DIAG_PLLDRC_CTRL lane 0: standard mode 0 takes PLL1), PHY_PLL_CFG 0x0506C01C bit 1 clear (PLL1 off): md.w 0x0506F006 1 bit 15 clear means the model is right; then mw.l 0x05060480 with bits 25:24 = 1 (mode 1, PLL0): bit 15 set
 */
static unsigned serdes10g_std_mode(TIJ7Serdes10GState *s, unsigned lane)
{
    if (serdes10g_pma_lane_iso(s, lane)) {
        return (s->regs[PHY_PMA_ISO_LINK_MODE(lane) / 2] >>
                ISO_LINK_STD_MODE_SHIFT) & 3;
    }
    return (serdes10g_word(s, WIZ_LANECTL(lane)) >> WIZ_P_STD_MODE_SHIFT) &
           3;
}

/*
 * The PLL whose clock the lane takes: XCVR_DIAG_PLLDRC_CTRL "Digital PLL
 * clock select standard mode m" (bits 3+4m:2+4m): 00b/01b PLL clock 0/1
 * from PLL0, 10b/11b from PLL1. The sheet reset 0012h selects PLL0 in
 * every mode; TI's Torrent tables pick PLL1 for the second link of a
 * multilink (e.g. 0009h, 0089h).
 */
static unsigned serdes10g_lane_pll(TIJ7Serdes10GState *s, unsigned lane)
{
    uint16_t c = s->regs[XCVR_DIAG_PLLDRC_CTRL(lane) / 2];

    return (c >> (2 + 4 * serdes10g_std_mode(s, lane))) & 2 ? 1 : 0;
}

/*
 * PMA lane isolation: the lane's xcvr_pllclk_en is PHY_PMA_ISO_XCVR_CTRL
 * bit 7 and its acknowledge (bit 15) follows once the PLL the lane
 * selects (serdes10g_lane_pll) is locked; out of PMA isolation the PHY
 * logic enables the clock of a running lane.
 */
static bool serdes10g_pma_pllclk_ack(TIJ7Serdes10GState *s, unsigned lane)
{
    bool pll = serdes10g_pll_locked(s, serdes10g_lane_pll(s, lane));

    if (serdes10g_pma_lane_iso(s, lane)) {
        return pll && (s->regs[PHY_PMA_ISO_XCVR_CTRL(lane) / 2] &
                       XCVR_PLL_CLK_EN);
    }
    return pll && serdes10g_lane_on(s, lane);
}

/*
 * The PMA power state (0-3: A0-A3) of a running lane, -1 for none: in
 * PHY macro isolation the level pipe_l*_powerdown (PHY_PCS_ISO_LINK_CTRL
 * bits 6:4, reset 2h) P0 is A0, the other PIPE states take none (their
 * PMA states silent); in PMA isolation the state the PMA took from the
 * xcvr_power_state_req request (F016h bits 5:0, reset 0h: no request),
 * one-hot, with its PLL clock enabled. TI's Torrent driver asks for A0 as
 * 01h, A2 as 04h, A3 as 08h and drops the request to 0 once it is
 * acknowledged, the lane staying in that state
 * (phy-cadence-torrent.c cdns_torrent_dp_set_power_state(), l.1129-1175),
 * so the PMA's state is the last request it took (pma_pwrst). Out of
 * isolation the controller's PIPE drives a running lane: A0.
 */
/* HW-VERIFY(serdes): a lane in PHY macro isolation is in the PMA power state A0 with pipe_l*_powerdown (D016h bits 6:4) at 0 (P0) and in no sending state otherwise; a lane in PMA isolation is in the state of the last request the PMA took (F016h bits 5:0, one-hot: A0 01h, A1 02h, A2 04h, A3 08h) while the lane ran with xcvr_pllclk_en (F006h bit 7) set and acknowledged; it keeps the state after the request returns to 0 and loses it when the lane stops or leaves PMA isolation; the reset power state (powerdown 2h, request 0h) is none; TI: sheet 251 D014h/F014h say the fields drive pipe_l*_powerdown and xcvr_power_state_req, the PIPE-to-PMA state mapping, the code of A1 and the state the PMA lane powers up in silent (TI Linux phy-cadence-torrent.c: A0 = 01h, A2 = 04h, A3 = 08h, the request dropped after the acknowledge); check: U-Boot on the EVM on an unused SERDES lane after the PHY is out of reset: mw.w 0x0506E01E 0x9001, mw.w 0x0506F002 1, mw.l 0x0506F01C 0x000A5A5A, md.l 0x0506F01C 1 reads 0 (no power state yet); mw.w 0x0506F006 0x0080, mw.w 0x0506F016 0x0001, mw.w 0x0506F016 0, md.l 0x0506F01C 1: 0x000A5A5A means the model is right */
static int serdes10g_pma_state(TIJ7Serdes10GState *s, unsigned lane)
{
    if (serdes10g_pma_lane_iso(s, lane)) {
        if (!serdes10g_pma_pllclk_ack(s, lane)) {
            return -1;
        }
        switch (s->pma_pwrst[lane]) {
        case 0x01:
            return 0;
        case 0x02:
            return 1;
        case 0x04:
            return 2;
        case 0x08:
            return 3;
        }
        return -1;
    }
    if (serdes10g_pcs_lane_iso(s, lane)) {
        return (s->regs[PHY_PCS_ISO_LINK_CTRL(lane) / 2] &
                ISO_LINK_POWERDOWN) == PIPE_POWERDOWN_P0 ? 0 : -1;
    }
    return 0;
}

/*
 * The lane's transmitter drives the line in its power state only when the
 * state's TX_PSC enables both the serializer (bit 0) and the driver
 * (bit 4); with the sheet resets that is A0 (FFh) only, A1-A3 (4AFh, 4AEh,
 * 4AEh) keep the driver off. Other TX_PSC bits (pre/post emphasis,
 * common mode, LFPS) are stored.
 */
/* HW-VERIFY(serdes): in near-end serial loopback a lane's transmitter sends in a power state only when that state's TX_PSC_An (TX lane 4200h + 2 n) has the serializer enable (bit 0) and the TX driver enable (bit 4) set, and its receiver locks and returns data only with RX_PSC_An (RX lane 8000h + 2 n) RX enable (bit 0), and reports signal detect only with RX signal detect enable (bit 8); TI: sheet 251 4200h-4206h and 8000h-8006h name the circuits each bit enables, the loopback point (before or after the driver) silent; check: U-Boot on the EVM on an unused SERDES lane, PHY out of reset and lane 0 enabled: mw.w 0x0506F002 1 (serial loopback), md.w 0x0506F000 1 bit 4 set; mw.w 0x05068000 0x091C (RX_PSC_A0 without RX enable), md.w 0x0506F000 1: bit 4 clear and md.w 0x0506F006 1 bit 3 still set means the model is right; restore 0x091D */
static bool serdes10g_tx_powered(TIJ7Serdes10GState *s, unsigned lane)
{
    int st = serdes10g_pma_state(s, lane);
    uint16_t on = TX_PSC_SER_EN | TX_PSC_DRV_EN;

    return st >= 0 && (s->regs[TX_PSC(lane, st) / 2] & on) == on;
}

/* the RX_PSC bits of the lane's power state, 0 without one */
static uint16_t serdes10g_rx_psc(TIJ7Serdes10GState *s, unsigned lane)
{
    int st = serdes10g_pma_state(s, lane);

    return st >= 0 ? s->regs[RX_PSC(lane, st) / 2] : 0;
}

/*
 * After any register write: a PMA lane in isolation takes a request it is
 * given while it runs; a lane that stops or leaves PMA isolation loses
 * its power state.
 */
static void serdes10g_pma_pwrst_update(TIJ7Serdes10GState *s)
{
    for (int n = 0; n < WIZ_LANES; n++) {
        uint8_t req = s->regs[PHY_PMA_ISO_PWRST_CTRL(n) / 2] & PWRST_REQ;

        if (!serdes10g_lane_on(s, n) || !serdes10g_pma_lane_iso(s, n)) {
            s->pma_pwrst[n] = 0;
        } else if (req) {
            s->pma_pwrst[n] = req;
        }
    }
}

/*
 * Near-end serial loopback (PHY_PMA_XCVR_LPBK bit 0) of a running lane:
 * the lane's receiver sees its own transmitter, unless that sends
 * electrical idle: a PIPE lane disabled by PHY_PIPE_LANE_DSBL ("will
 * transmit electrical idle"), or in PHY macro isolation pipe_tx_elec_idle
 * from PHY_PIPE_ISO_TX_CTRL bit 4, or a transmitter the isolation
 * registers leave out of its working power state (serdes10g_tx_powered).
 * In PMA isolation the PCS is bypassed.
 */
/* HW-VERIFY(serdes): in near-end serial loopback a lane disabled by PHY_PIPE_LANE_DSBL (C00Ah bit n), or one in PHY macro isolation with PHY_PIPE_ISO_TX_CTRL bit 4 (pipe_tx_elec_idle) set, loses CDR lock and signal detect, while PMA lane isolation ignores both; TI: sheet 251 C008h: a disabled lane sends electrical idle and gives no data on the PIPE Rx side; D000h sets pipe_tx_elec_idle; what the PMA's own loopback receiver then reports silent; check: U-Boot on the EVM, SERDES0 out of reset with lane 0 enabled: mw.w 0x0506F002 1 (serial loopback), md.w 0x0506F000 1 bit 4 set; mw.w 0x0506C00A 1, md.w 0x0506F000 1: bit 4 clear means the model is right */
static bool serdes10g_lpbk_signal(TIJ7Serdes10GState *s, unsigned lane)
{
    if (!serdes10g_lane_on(s, lane) ||
        !(s->regs[PHY_PMA_XCVR_LPBK(lane) / 2] & LPBK_SERIAL_EN)) {
        return false;
    }
    /* the serializer runs on the lane's PLL clock */
    if (!serdes10g_pma_pllclk_ack(s, lane) ||
        !serdes10g_tx_powered(s, lane)) {
        return false;
    }
    if (serdes10g_pma_lane_iso(s, lane)) {
        return true;
    }
    if (s->regs[PHY_PIPE_LANE_DSBL / 2] & (1u << lane)) {
        return false;
    }
    return !(serdes10g_pcs_lane_iso(s, lane) &&
             (s->regs[PHY_PIPE_ISO_TX_CTRL(lane) / 2] & ISO_TX_ELEC_IDLE));
}

/*
 * What the lane's receiver makes of the loopback signal in its power
 * state: CDR lock and data need RX_PSC RX enable ("the CDRLF, Sampler,
 * FE, and Deserializer"), signal detect needs RX signal detect enable.
 */
static bool serdes10g_rx_cdr(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_lpbk_signal(s, lane) &&
           (serdes10g_rx_psc(s, lane) & RX_PSC_RX_EN);
}

static bool serdes10g_rx_sigdet(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_lpbk_signal(s, lane) &&
           (serdes10g_rx_psc(s, lane) & RX_PSC_SD_EN);
}

/*
 * PIPE Rx in PHY macro isolation: data the lane receives in loopback is
 * the data PHY_PCS_ISO_TX_DATA / _TX_CTRL data_k send, once the lane's
 * phy_l*_reset_n (PHY_PCS_ISO_LINK_CTRL bit 0) is released.
 */
/* HW-VERIFY(serdes): in PHY macro isolation with near-end serial loopback, PHY_PCS_ISO_RX_DATA (D01Ch) returns PHY_PCS_ISO_TX_DATA (D00Ch) and PHY_PCS_ISO_RX_CTRL data_k (15:12) the TX_CTRL data_k, with pipe_rx_valid and pipe_align_detect set, pipe_rx_elec_idle clear and pipe_rx_status 0, once pipe_l*_powerdown (D016h bits 6:4) is P0, at once and in all 32 bits whatever pipe_l*_32bit_sel and the line coding; TI: sheet 251 D00Ch/D01Ch "Drives pipe_tx_data" / "Current value of pipe_rx_data", the PCS latency, alignment time and data width in loopback silent; check: U-Boot on the EVM on an unused SERDES lane after the PHY is out of reset: mw.w 0x0506E01E 0x8001 (isolation, PHY macro, lane 0), mw.w 0x0506D016 0x0001 (powerdown P0, phy_l0_reset_n released), mw.w 0x0506F002 1, mw.l 0x0506D00C 0x12345678, md.l 0x0506D01C 1 and md.w 0x0506D010 1: 0x12345678 with bit 5 set means the model is right (with D016h at its reset 0x0023, powerdown 2, both read 0 and bit 5 clear) */
static bool serdes10g_pcs_rx_valid(TIJ7Serdes10GState *s, unsigned lane)
{
    return serdes10g_pcs_lane_iso(s, lane) &&
           (s->regs[PHY_PCS_ISO_LINK_RESET_N(lane) / 2] & 1u) &&
           serdes10g_rx_cdr(s, lane);
}

/*
 * PMA rx_rd in PMA lane isolation: in loopback the 20 bits tx_td that
 * PHY_PMA_ISO_DATA was written with, with the lane's tx_reset_n and
 * rx_reset_n (PHY_PMA_ISO_LINK_MODE bits 15, 14) released; else nothing
 * is received (no far end).
 */
/* HW-VERIFY(serdes): in PMA lane isolation with near-end serial loopback a read of PHY_PMA_ISO_DATA (F01Ch) returns at once the 20 bits last written to it (tx_td) once the lane took the power state A0 with its PLL clock enabled, and 0 without loopback, without that power state, or with tx_reset_n or rx_reset_n (F014h bits 15, 14) low; TI: sheet 251 F01Ch "Current value of rx_rd" and "can be written and the value will drive tx_td", the loopback latency and bit alignment silent; check: U-Boot on the EVM on an unused lane after the PHY is out of reset: mw.w 0x0506E01E 0x9001 (isolation, PMA mode, lane 0), mw.w 0x0506F006 0x0080 (xcvr_pllclk_en), mw.w 0x0506F016 0x0001 (power state A0; md.w 0x0506F016 1 shows 0x0101), mw.w 0x0506F002 1, mw.l 0x0506F01C 0x000A5A5A, md.l 0x0506F01C 1: 0x000A5A5A (or a bit rotation of it) means the model is right */
static uint32_t serdes10g_pma_rx_rd(TIJ7Serdes10GState *s, unsigned lane)
{
    uint16_t m = s->regs[PHY_PMA_ISO_LINK_MODE(lane) / 2];

    if (!serdes10g_pma_lane_iso(s, lane) || !serdes10g_rx_cdr(s, lane) ||
        (m & (ISO_LINK_TX_RESET_N | ISO_LINK_RX_RESET_N)) !=
        (ISO_LINK_TX_RESET_N | ISO_LINK_RX_RESET_N)) {
        return 0;
    }
    return s->pma_iso_td[lane];
}

/* CTRL_MMR0 SERDESn_LNm_CTRL LANE_FUNC_SEL, 0 without the link. */
static unsigned serdes10g_lane_func(TIJ7Serdes10GState *s, unsigned lane)
{
    uint32_t v = 0;

    if (s->ctrl_mmr) {
        ti_k3_ctrlmmr_rw_get(s->ctrl_mmr,
                             s->ln_ctrl + 4 * serdes10g_lane_ip(s, lane), &v);
    }
    return v & 3;
}

static const Serdes10GIf *serdes10g_lane_if(TIJ7Serdes10GState *s,
                                            unsigned lane)
{
    unsigned idx = s->index < 5 ? s->index : 0;

    return &serdes10g_if[idx][serdes10g_lane_ip(s, lane)]
                        [serdes10g_lane_func(s, lane)];
}

/*
 * LANESTSn: IP_SEL the lane's IP selection; MASTER for the base lane of
 * a link: a one-lane interface, or a multi-lane one whose lower lane
 * isn't enabled with the same IP selection (the agent's reading).
 */
/* HW-VERIFY(serdes): WIZ LANESTSn MASTER (bit 1) is set for the base lane of a link only: a one-lane interface, or the lowest enabled lane of a multi-lane interface with the same IP selection; TI: sheet 251 names the field and TRM Table 12-196 names the interfaces per lane; neither says which lane of a multi-lane link reports MASTER; check: Linux on the EVM with PCIe1 x2 up on SERDES0 lanes 0 and 1: devmem2 0x0506048C w and devmem2 0x050604CC w: bit 1 set on lane 0 and clear on lane 1 means the model is right; bits 5:4 should equal the lane function select in CTRLMMR_SERDES0_LN0_CTRL (0x00104080) and LN1_CTRL (0x00104084) */
static uint16_t serdes10g_lanests(TIJ7Serdes10GState *s, unsigned lane)
{
    unsigned sel = serdes10g_lane_func(s, lane);
    uint16_t v = sel << WIZ_LANESTS_IP_SEL_SHIFT;
    const Serdes10GIf *f = serdes10g_lane_if(s, lane);

    if (serdes10g_lane_enabled(s, lane) && f->name &&
        (!f->multi || lane == 0 || !serdes10g_lane_enabled(s, lane - 1) ||
         serdes10g_lane_func(s, lane - 1) != sel)) {
        v |= WIZ_LANESTS_MASTER;
    }
    return v;
}

/*
 * The CPSW9G's Q/SGMII lane @enet (1-8): whether this SERDES drives it (a
 * PHY lane whose CTRL_MMR0 lane function select names it), and in
 * *locked whether the PHY's PLL is locked and that lane runs: the lock
 * the CPSGMII block of the port reports (STATUS LOCK), which TI's Enet
 * LLD checks before it configures an SGMII/QSGMII port (cpsw_macport.c
 * CpswMacPort_setSgmiiInterface(): "Confirm SERDES PLL is locked before
 * configuring the port"). The PLL lock is TI's CSL "PLL_OK" poll
 * (csl_serdes3.c CSL_serdesGetPLLStatus(): bit 22 of the word at E000h,
 * PHY_PMA_CMN_CTRL2 bit 6, PLL0 locked), or PLL1's.
 */
/* HW-VERIFY(serdes): a CPSW9G port's CPSGMII STATUS LOCK (bit 4) is set exactly while the SERDES lane routed to its Q/SGMII lane runs (WIZ LANECTLn P_ENABLE, PHY out of reset) and the Torrent PLL0 or PLL1 is locked; TI: sheet 70 names the field "Lock" only, TI's Enet LLD reads it as "SERDES PLL is locked" (cpsw_macport.c l.2400-2408) and the SERDESn_LNm_CTRL texts of sheet 76 name the Q/SGMII lane each select drives, the wiring of lock from the SERDES to the CPSGMII block silent; check: on the EVM with ETHFW's QSGMII card in ENET-EXP-1 after ETHFW is up: devmem2 0x0C000114 w (port 1 STATUS) reads bit 4 set; then clear P_ENABLE (bit 31) of SERDES2 LANECTL2 (0x05020500, read it first and write it back without bit 31) and read 0x0C000114 again: bit 4 clear means the model is right */
bool ti_j7_serdes10g_enet_lane(TIJ7Serdes10GState *s, unsigned enet,
                               bool *locked)
{
    for (unsigned lane = 0; lane < WIZ_LANES; lane++) {
        if (enet && serdes10g_lane_if(s, lane)->enet == enet) {
            *locked = serdes10g_lane_on(s, lane) &&
                      (serdes10g_pll_locked(s, 0) ||
                       serdes10g_pll_locked(s, 1));
            return true;
        }
    }
    *locked = false;
    return false;
}

/*
 * Whether a lane of this SERDES carries PCIe @pcie (its CTRL_MMR0 lane
 * function select names "PCIe<pcie> lane k", TRM Table 12-196) while its
 * PLL0 or PLL1 is locked: the SERDES PLL TRM 12.2.3.3.1.3 wants
 * "initialized prior to accessing the PCIe core" (ti-j7-pcie's gate).
 */
bool ti_j7_serdes10g_pcie_pll(TIJ7Serdes10GState *s, unsigned pcie)
{
    g_autofree char *prefix = g_strdup_printf("PCIe%u lane", pcie);

    for (unsigned lane = 0; lane < WIZ_LANES; lane++) {
        const char *name = serdes10g_lane_if(s, lane)->name;

        if (name && g_str_has_prefix(name, prefix)) {
            return serdes10g_pll_locked(s, 0) || serdes10g_pll_locked(s, 1);
        }
    }
    return false;
}

/*
 * The state change monitor (sheet 250 C014h, D024h): a power state change
 * of a lane that does not complete within PHY_STATE_CHG_TIMEOUT (bits 19:4
 * of a count of APB clock cycles) sets the lane's PHY_INTERRUPT_STS bit 0
 * ("Only set high by power state change timeout if bit[1] == 0") and
 * asserts phy_interrupt_ln_XX, which the WIZ reports as the lane's
 * PHY_PWR_TIMEOUT raw status (440h "the lane power state took too long").
 * "Only the master lane's state change monitor for a link is enabled."
 * In the model a power-up completes at once, unless the test input
 * "test-lane-stall" holds the lane; the power state fields 10:8 and 6:4
 * stay 0 (the sheet's code list is cut off).
 */
static void serdes10g_monitor_arm(TIJ7Serdes10GState *s)
{
    int64_t next = 0;

    for (int n = 0; n < WIZ_LANES; n++) {
        if (s->lane_deadline[n] && (!next || s->lane_deadline[n] < next)) {
            next = s->lane_deadline[n];
        }
    }
    if (next) {
        timer_mod(s->monitor, next);
    } else {
        timer_del(s->monitor);
    }
}

static void serdes10g_monitor_expire(void *opaque)
{
    TIJ7Serdes10GState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int n = 0; n < WIZ_LANES; n++) {
        uint16_t *sts = &s->regs[PHY_INTERRUPT_STS(n) / 2];

        if (!s->lane_deadline[n] || s->lane_deadline[n] > now) {
            continue;
        }
        s->lane_deadline[n] = 0;
        if (!serdes10g_lane_req(s, n) || serdes10g_lane_on(s, n) ||
            !(*sts & INT_STS_MON_EN) ||
            !(serdes10g_lanests(s, n) & WIZ_LANESTS_MASTER)) {
            continue;
        }
        if (!(*sts & INT_STS_RATE)) {
            *sts |= INT_STS_PWR;
        }
        s->regs[WIZ_IRQ_RAW / 2] |= 1u << n;
    }
    serdes10g_update_irq(s);
    serdes10g_monitor_arm(s);
}

/* After any register write: lanes newly asked to run start their timeout */
static void serdes10g_lanes_update(TIJ7Serdes10GState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint8_t req = 0;

    for (int n = 0; n < WIZ_LANES; n++) {
        if (!serdes10g_lane_req(s, n)) {
            s->lane_deadline[n] = 0;
            continue;
        }
        req |= 1u << n;
        if (!(s->lane_req & (1u << n)) && !serdes10g_lane_on(s, n)) {
            uint64_t cycles = (uint64_t)s->regs[PHY_STATE_CHG_TIMEOUT / 2]
                              << 4;

            s->lane_deadline[n] = now + MAX(cycles, 1) * STATE_CHG_CYCLE_NS;
        }
    }
    s->lane_req = req;
    serdes10g_monitor_arm(s);
}

/*
 * PLL n ready, clock enable acknowledged and locked, else disabled.
 * Linux's DP path clears and sets the raw enables and polls disabled and
 * ready (phy-cadence-torrent.c l.1290-1355).
 */
static uint16_t serdes10g_cmn_ctrl2(TIJ7Serdes10GState *s)
{
    uint16_t v = s->regs[PHY_PMA_CMN_CTRL2 / 2] & ~CMN_CTRL2_STATUS;

    for (int n = 0; n < 2; n++) {
        bool locked = serdes10g_pll_locked(s, n);
        bool ack = locked;

        if (serdes10g_pma_cmn_iso(s)) {
            ack = locked &&
                  (s->regs[PHY_PMA_ISO_PLL_CTRL0 / 2] & (1u << (2 + n)));
        }
        if (locked) {
            v |= CMN_CTRL2_PLL_LOCKED(n);
        }
        if (ack) {
            v |= CMN_CTRL2_PLL_CLK_EN_ACK(n) | CMN_CTRL2_PLL_READY(n);
        }
        if (!serdes10g_pll_en(s, n) || !serdes10g_cmn_running(s)) {
            v |= CMN_CTRL2_PLL_DISABLED(n);
        }
    }
    return v;
}

/* Per-lane register: lane number for base + 0x200 n (n < 4), else -1. */
static int serdes10g_lane_of(hwaddr offset, hwaddr base, hwaddr stride)
{
    if (offset < base || offset >= base + stride * WIZ_LANES ||
        (offset - base) % stride) {
        return -1;
    }
    return (offset - base) / stride;
}

static void serdes10g_set(uint16_t *v, uint16_t bits, bool on)
{
    *v = on ? (*v | bits) : (*v & ~bits);
}

/*
 * External reference clock active detect (sheet 251 C020h-C028h): a start
 * waits the start delay (C026h bits 7:0), counts the external refclk
 * cycles during the measurement interval (C024h) and captures the result
 * after the end delay (bits 15:8), all in APB clock cycles; the clock is
 * detected when the count is at least THRES_LOW and at most THRES_HIGH.
 * The sheet's defaults (interval 3E8h, thresholds 1C2h..2742h) are for a
 * 100 MHz refclk and an APB clock of 10 to 200 MHz: 500 cycles counted.
 * HW-VERIFY(serdes): the refclk detect measures the SERDES external reference clock at the board's rate (property ext-refclk-hz, 100 MHz by default) with a 200 MHz APB clock, and its thresholds and delays are latched when the start bit is written; TI: sheet 251 C020h/C024h give the defaults "based on 100MHz reference clock" and 5 us "for 200 MHz apb_clk", the EVM's refclk rate and when the fields are sampled silent; check: U-Boot on the EVM with SERDES0 out of reset: mw.w 0x0506C028 1, md.w 0x0506C028 1 reads 0x0300; mw.w 0x0506C020 0x01F5 (low threshold 501), mw.w 0x0506C028 1, md.w 0x0506C028 1: 0x0100 (valid, not detected) means a 100 MHz refclk counted 500 times as in the model
 */
static void serdes10g_refclk_det_start(TIJ7Serdes10GState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint16_t interval = s->regs[PHY_REFCLK_DET_INTERVAL / 2];
    uint16_t dly = s->regs[PHY_REFCLK_DET_OP_DELAY / 2];
    uint64_t count = muldiv64(interval, s->ext_refclk_hz, APB_HZ);

    if (s->refclk_det_done >= 0 && now < s->refclk_det_done) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: refclk detect "
                      "started before the previous one completed\n",
                      s->index);
    }
    s->refclk_det_found =
        count >= s->regs[PHY_REFCLK_DET_THRES_LO / 2] &&
        count <= s->regs[PHY_REFCLK_DET_THRES_HI / 2];
    s->refclk_det_done = now + (int64_t)((dly & 0xff) + interval +
                                         (dly >> 8)) * APB_CYCLE_NS;
}

/*
 * Time (ns) of @cycles of the PMA's digital reference clock: the external
 * refclk divided by SERDES_TOP_CTRL PMA_CMN_REFCLK_DIG_DIV (27:26: by 1,
 * 2, 4, 8; reset 2h, divide by 4, meant for a 100 MHz reference clock).
 * INT64_MAX without a refclk.
 */
static int64_t serdes10g_refclk_dig_ns(TIJ7Serdes10GState *s,
                                       uint32_t cycles)
{
    unsigned div = 1u << ((serdes10g_word(s, WIZ_SERDES_TOP_CTRL) >>
                           WIZ_REFCLK_DIG_DIV_SHIFT) & 3);

    if (!s->ext_refclk_hz) {
        return INT64_MAX;
    }
    return muldiv64((uint64_t)cycles * div, NANOSECONDS_PER_SECOND,
                    s->ext_refclk_hz);
}

/*
 * PMA isolation receiver detection: the state machine waits
 * TX_RCVDET_ST_TMR clocks between starting the detection and checking
 * its result (reset 9C4h, "The default required wait time is 100us").
 * HW-VERIFY(serdes): TX_RCVDET_ST_TMR counts the PMA digital refclk (the refclk divided by SERDES_TOP_CTRL PMA_CMN_REFCLK_DIG_DIV, 25 MHz for 100 MHz / 4), so tx_rcv_detect_done (F006h bit 10) rises ST_TMR x 40 ns (100 us at the reset 9C4h) after tx_rcv_detect_en (bit 9) is set; TI: sheet 251 4244h "number of clocks", which clock silent (9C4h = 2500 cycles for 100 us gives 25 MHz); check: U-Boot on the EVM, SERDES0 lane 0 in PMA isolation running (mw.w 0x0506E01E 0x9001, mw.w 0x0506F006 0x0080): mw.w 0x05064246 0xFFFF (2.6 ms), mw.w 0x0506F006 0x0280, md.w 0x0506F006 1 at once: bit 10 clear means the wait is modelled right
 */
static bool serdes10g_rcvdet_done(TIJ7Serdes10GState *s, unsigned lane)
{
    int64_t t = serdes10g_refclk_dig_ns(s,
                    s->regs[TX_RCVDET_ST_TMR(lane) / 2]);

    return s->rcvdet_start[lane] >= 0 && t != INT64_MAX &&
           qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >=
           s->rcvdet_start[lane] + t;
}

static uint16_t serdes10g_read16(TIJ7Serdes10GState *s, hwaddr offset)
{
    uint16_t v = s->regs[offset / 2];
    int ln;

    if (offset >= WIZ_BASE && offset < WIZ_END) {
        if (offset == WIZ_IRQ_STATUS) {
            return s->regs[WIZ_IRQ_RAW / 2] & s->regs[WIZ_IRQ_EN_SET / 2];
        }
        if (offset == WIZ_IRQ_EN_CLR) {
            return s->regs[WIZ_IRQ_EN_SET / 2];
        }
        ln = serdes10g_lane_of(offset, WIZ_LANESTS(0), 0x40);
        if (ln >= 0) {
            return serdes10g_lanests(s, ln);
        }
        /*
         * LANALIGNn: with Pn_ALIGN ("will auto align the RAW interface to
         * 8B10B comma characters") a lane that receives its own 8B10B
         * stream in serial loopback aligns: ALIGN_RX_DETECT, and
         * ALIGN_RX_DELAY 0 (the model's data is never bit-shifted).
         * HW-VERIFY(serdes): WIZ LANALIGNn reads 100h (ALIGN_RX_DETECT, delay 0) once lane n with LANECTLn P_ALIGN (bit 29) set receives in near-end serial loopback (CDR locked), and 0 otherwise; TI: sheet 250 488h "indicates that alignment has happened and the ip0_align_rx_delay is valid", the delay found after a loopback and whether the IP's own transmit data must carry commas silent; check: Linux on the EVM with an SGMII port on SERDES2 lane 2 up (ETHFW): devmem2 0x05020500 w shows bit 29; devmem2 0x05020508 w: bit 8 set with the link up (delay 5:0 any) confirms alignment is reported, then the loopback case: devmem2 0x0502F402 h 1 and read 0x05020508 again
         */
        ln = serdes10g_lane_of(offset, WIZ_LANALIGN(0), 0x40);
        if (ln >= 0) {
            return (serdes10g_word(s, WIZ_LANECTL(ln)) & WIZ_P_ALIGN) &&
                   serdes10g_rx_cdr(s, ln) ? WIZ_ALIGN_RX_DETECT : 0;
        }
        return v;
    }
    /* HW-VERIFY(serdes): while WIZ SERDES_CTRL POR_EN (bit 31) is set, reads of the PHY, PCS and PMA registers return 0 and writes are dropped, and the registers are at their reset values once it is cleared; TI: sheet 251 SERDES_CTRL POR_EN says it places the SERDES in a reset state and access to the SERDES registers is ignored, without saying what a read returns; check: U-Boot on the EVM on a SERDES nothing uses yet (SERDES0 before PCIe is started): save md.l 0x05060404 1, mw.l 0x05060404 0x80000000, md.w 0x0506C01C 1 (PHY_PLL_CFG): 0 means the model is right, the reset value or a bus error means not; restore SERDES_CTRL (side effect: the SERDES is reset) */
    if (serdes10g_por(s)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: read 0x%04"
                      HWADDR_PRIx " while WIZ POR_EN holds the SERDES in "
                      "reset: ignored\n", s->index, offset);
        return 0;
    }
    switch (offset) {
    case PHY_PMA_CMN_CTRL1:
        serdes10g_set(&v, PHY_PMA_CMN_READY, serdes10g_cmn_running(s));
        /*
         * The refclk receiver is powered down while the PHY is disabled,
         * or by PHY_ISO_CMN_CTRL bit 4 in isolation mode.
         */
        serdes10g_set(&v, PHY_PMA_REFCLK_ACTIVE, serdes10g_phy_reset_n(s) &&
                      !(serdes10g_cmn_iso(s) &&
                        (s->regs[PHY_ISO_CMN_CTRL / 2] &
                         PHY_ISO_REFCLK_PWRDN)));
        serdes10g_set(&v, PHY_PMA_SUSPEND_ACK, serdes10g_pma_cmn_iso(s) &&
                      (s->regs[PHY_PMA_ISO_CMN_CTRL / 2] &
                       PMA_ISO_SUSPEND_REQ));
        return v;
    case PHY_PMA_CMN_CTRL2:
        return serdes10g_cmn_ctrl2(s);
    case PHY_PMA_ISO_CMN_CTRL:
        serdes10g_set(&v, PMA_ISO_CLK_STOP_ACK, serdes10g_pma_cmn_iso(s) &&
                      (v & PMA_ISO_CLK_STOP_REQ));
        return v;
    case PHY_ISO_CMN_CTRL:
        serdes10g_set(&v, PHY_ISO_REFCLK_REQD, serdes10g_phy_reset_n(s));
        return v;
    case PHY_REFCLK_DET_ISO_CTRL:
        v &= ~(REFCLK_DET_VALID | REFCLK_DET_DETECTED);
        if (s->refclk_det_done >= 0 &&
            qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= s->refclk_det_done) {
            v |= REFCLK_DET_VALID |
                 (s->refclk_det_found ? REFCLK_DET_DETECTED : 0);
        }
        return v;
    case PHY_AUTO_CFG_SPDUP:
        serdes10g_set(&v, SPDUP_DONE, serdes10g_phy_reset_n(s) &&
                      (v & SPDUP_EN));
        return v;
    case CMN_CDIAG_CDB_PWRI:
    case CMN_CDIAG_XCVRC_PWRI:
        /* the input overrides drive the island: acks follow requests */
        if (v & PWRI_IN_OVRD_EN) {
            serdes10g_set(&v, PWRI_SUSPEND_ACK, v & PWRI_SUSPEND_REQ);
            serdes10g_set(&v, PWRI_RECOVER_ACK, v & PWRI_RECOVER_REQ);
        }
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PCS_ISO_LINK_CTRL(0), 0x200);
    if (ln >= 0) {
        /* pipe_phy_status low once the PHY and the lane run */
        serdes10g_set(&v, ISO_LINK_PHY_STATUS, !serdes10g_lane_on(s, ln));
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_INTERRUPT_STS(0), 0x200);
    if (ln >= 0) {
        /* both event bits clear upon read */
        s->regs[offset / 2] &= ~INT_STS_EVENTS;
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PMA_XCVR_CTRL(0), 0x200);
    if (ln >= 0) {
        bool lpbk = serdes10g_rx_cdr(s, ln);

        v &= ~XCVR_BIST_STATUS;
        serdes10g_set(&v, XCVR_CDR_LOCKED, lpbk);
        return v;
    }
    ln = serdes10g_lane_of(offset, RX_CDRLF_CNFG2(0), 0x400);
    if (ln >= 0) {
        serdes10g_set(&v, CDRLF_FPHL_LOCKED, serdes10g_rx_cdr(s, ln));
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PMA_ISO_XCVR_CTRL(0), 0x200);
    if (ln >= 0) {
        bool on = serdes10g_lane_on(s, ln);
        bool iso = serdes10g_pma_lane_iso(s, ln);
        bool lpbk = serdes10g_rx_sigdet(s, ln);

        serdes10g_set(&v, XCVR_PLL_CLK_EN_ACK,
                      serdes10g_pma_pllclk_ack(s, ln));
        /*
         * no far-end receiver on any lane: detection ends after
         * TX_RCVDET_ST_TMR, none found
         */
        serdes10g_set(&v, XCVR_RCV_DETECT_DONE, on && iso &&
                      (v & XCVR_RCV_DETECT_EN) &&
                      serdes10g_rcvdet_done(s, ln));
        v &= ~(XCVR_RCV_DETECTED | XCVR_LFPS_DETECT);
        serdes10g_set(&v, XCVR_SIGNAL_DETECT, lpbk);
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PMA_ISO_PWRST_CTRL(0), 0x200);
    if (ln >= 0) {
        v &= ~(PWRST_REQ << PWRST_ACK_SHIFT);
        if (serdes10g_lane_on(s, ln) && serdes10g_pma_lane_iso(s, ln)) {
            v |= (v & PWRST_REQ) << PWRST_ACK_SHIFT;
        }
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PMA_PSM_STATE_HI(0), 0x200);
    if (ln >= 0) {
        serdes10g_set(&v, PSM_READY, serdes10g_lane_on(s, ln));
        return v;
    }
    ln = serdes10g_lane_of(offset, PHY_PCS_ISO_RX_CTRL(0), 0x200);
    if (ln >= 0) {
        bool valid = serdes10g_pcs_rx_valid(s, ln);
        uint16_t k = s->regs[PHY_PIPE_ISO_TX_CTRL(ln) / 2] & ISO_TX_DATA_K;

        /* rx_status: no error in loopback, so 0 (and 0 after the read) */
        v &= ~(ISO_RX_DATA_K | ISO_RX_VALID | ISO_RX_ELEC_IDLE |
               ISO_RX_ALIGN_DETECT | ISO_RX_STATUS);
        if (valid) {
            v |= k | ISO_RX_VALID | ISO_RX_ALIGN_DETECT;
        }
        serdes10g_set(&v, ISO_RX_ELEC_IDLE, !(serdes10g_rx_sigdet(s, ln) &&
                      !serdes10g_pma_lane_iso(s, ln)));
        return v;
    }
    ln = serdes10g_lane_of(offset & ~2, PHY_PCS_ISO_RX_DATA(0), 0x200);
    if (ln >= 0) {
        hwaddr tx = PHY_PCS_ISO_TX_DATA(ln) + (offset & 2);

        return serdes10g_pcs_rx_valid(s, ln) ? s->regs[tx / 2] : 0;
    }
    ln = serdes10g_lane_of(offset & ~2, PHY_PMA_ISO_DATA(0), 0x200);
    if (ln >= 0) {
        uint32_t rd = serdes10g_pma_rx_rd(s, ln);

        return (offset & 2) ? rd >> 16 : rd & 0xffff;
    }
    return v;
}

static uint64_t serdes10g_read(void *opaque, hwaddr offset, unsigned size)
{
    TIJ7Serdes10GState *s = opaque;
    uint64_t v = serdes10g_read16(s, offset);

    if (size == 4) {
        v |= (uint64_t)serdes10g_read16(s, offset + 2) << 16;
    }
    trace_ti_j7_serdes10g_read(s->index, offset, v, size);
    return v;
}

static void serdes10g_log_once(TIJ7Serdes10GState *s, hwaddr offset)
{
    const char *what;

    if (test_and_set_bit(offset / 2, s->logged)) {
        return;
    }
    if (offset >= WIZ_SERDES_TOP_CTRL && offset < WIZ_SERDES_TYPEC) {
        what = "WIZ reference clock selects, modes and dividers stored "
               "(no clock tree behind them)";
    } else if (offset >= WIZ_BASE && offset < WIZ_END) {
        what = "WIZ register stored (lane swap, clock selects, dividers, "
               "alignment and test bus have no effect)";
    } else if (offset >= 0xc000) {
        what = "PHY register stored (PCS/PMA settings beyond reset, PLL "
               "enable, isolation and lane status have no effect)";
    } else {
        what = "Torrent CDB register stored only (PLL dividers, lane "
               "rate, equalisation and calibration have no effect)";
    }
    qemu_log_mask(LOG_UNIMP, "ti-j7-serdes10g%u: write 0x%04" HWADDR_PRIx
                  ": %s\n", s->index, offset, what);
}

/* POR_EN: the SERDES (PHY, PCS, PMA and CDB registers) back to reset. */
/* No refclk or receiver detection under way or done */
static void serdes10g_timed_reset(TIJ7Serdes10GState *s)
{
    s->refclk_det_done = -1;
    s->refclk_det_found = 0;
    for (int n = 0; n < WIZ_LANES; n++) {
        s->rcvdet_start[n] = -1;
    }
}

static void serdes10g_por_reset(TIJ7Serdes10GState *s)
{
    for (unsigned i = 0; i < REG_NUM; i++) {
        hwaddr o = 2 * i;
        const Serdes10GReg *r;

        if (o >= WIZ_BASE && o < WIZ_END) {
            continue;
        }
        r = serdes10g_reg(o);
        s->regs[i] = r ? r->reset : 0;
    }
    /* the PMA lanes' tx_td (F01Ch reset 0h) and power states go too */
    memset(s->pma_iso_td, 0, sizeof(s->pma_iso_td));
    memset(s->pma_pwrst, 0, sizeof(s->pma_pwrst));
    serdes10g_timed_reset(s);
}

static void serdes10g_lane_log(TIJ7Serdes10GState *s, unsigned lane)
{
    const Serdes10GIf *f = serdes10g_lane_if(s, lane);

    qemu_log_mask(LOG_UNIMP, "ti-j7-serdes10g%u: lane %u enabled as %s "
                  "(IP%u): lane and PLL status modelled, no serial data "
                  "path\n", s->index, lane, f->name ? f->name :
                  "no interface", serdes10g_lane_func(s, lane) + 1);
}

static void serdes10g_wiz_write16(TIJ7Serdes10GState *s, hwaddr offset,
                                  uint16_t v, const Serdes10GReg *r)
{
    uint16_t *p = &s->regs[offset / 2];
    bool por = serdes10g_por(s);
    bool en[WIZ_LANES];

    switch (offset) {
    case WIZ_IRQ_RAW:           /* W1TS: software sets a raw event */
    case WIZ_IRQ_EN_SET:
        *p |= v & WIZ_IRQ_MASK;
        serdes10g_update_irq(s);
        return;
    case WIZ_IRQ_STATUS:        /* W1TC: clears the raw event */
        s->regs[WIZ_IRQ_RAW / 2] &= ~(v & WIZ_IRQ_MASK);
        serdes10g_update_irq(s);
        return;
    case WIZ_IRQ_EN_CLR:
        s->regs[WIZ_IRQ_EN_SET / 2] &= ~(v & WIZ_IRQ_MASK);
        serdes10g_update_irq(s);
        return;
    case WIZ_IRQ_RAW + 2:
    case WIZ_IRQ_STATUS + 2:
    case WIZ_IRQ_EN_SET + 2:
    case WIZ_IRQ_EN_CLR + 2:
        return;                 /* reserved */
    }
    if (r && !r->rw) {
        if (v != *p) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: write 0x%04x "
                          "to read-only 0x%04" HWADDR_PRIx " ignored\n",
                          s->index, v, offset);
        }
        return;
    }
    if (r) {
        v = (*p & ~r->rw) | (v & r->rw);
    }
    /*
     * Sheet 250 40Ch: PLL0_REFCLK_SEL, REFCLK_TERM_DIS, REFCLK_DIG_SEL and
     * PLL1_REFCLK_SEL are "write protected when register field
     * phy_reset_n is a '1'" (the value the register holds before this
     * write); PHY_RESET_N and PHY_EN_REFCLK stay writable.
     */
    if (offset == WIZ_SERDES_RST + 2 && (*p & (WIZ_PHY_RESET_N >> 16))) {
        uint16_t prot = WIZ_RST_PROTECTED >> 16;

        if ((v ^ *p) & prot) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: SERDES_RST "
                          "reference clock fields are write protected while "
                          "PHY_RESET_N is 1: kept\n", s->index);
        }
        v = (v & ~prot) | (*p & prot);
    }
    /*
     * 410h: LN10_SWAP cannot be written while reg_p0_enable or
     * reg_p1_enable is 1, LN23_SWAP likewise with p2 / p3.
     */
    if (offset == WIZ_SERDES_TYPEC + 2) {
        uint16_t prot = 0;

        if ((serdes10g_word(s, WIZ_LANECTL(0)) |
             serdes10g_word(s, WIZ_LANECTL(1))) & WIZ_P_ENABLE) {
            prot |= WIZ_LN10_SWAP >> 16;
        }
        if ((serdes10g_word(s, WIZ_LANECTL(2)) |
             serdes10g_word(s, WIZ_LANECTL(3))) & WIZ_P_ENABLE) {
            prot |= WIZ_LN23_SWAP >> 16;
        }
        if ((v ^ *p) & prot) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: SERDES_TYPEC "
                          "lane swap is write protected while a lane of the "
                          "pair has P_ENABLE: kept\n", s->index);
        }
        v = (v & ~prot) | (*p & prot);
    }
    /* sheet 250 408h: the clock modes are set before the reset release */
    if (offset == WIZ_SERDES_TOP_CTRL + 2 && serdes10g_phy_reset_n(s) &&
        (v ^ *p)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: reference "
                      "clock setting 0x%04" HWADDR_PRIx " changed while "
                      "PHY_RESET_N is 1 (must be set before)\n",
                      s->index, offset);
    }
    for (int n = 0; n < WIZ_LANES; n++) {
        en[n] = serdes10g_lane_enabled(s, n);
    }
    if (offset != WIZ_SERDES_RST + 2 && offset != WIZ_SERDES_CTRL + 2 &&
        offset != WIZ_SERDES_TYPEC + 2 &&
        serdes10g_lane_of(offset, WIZ_LANECTL(0) + 2, 0x40) < 0) {
        serdes10g_log_once(s, offset);
    }
    *p = v;
    if (!por && serdes10g_por(s)) {
        serdes10g_por_reset(s);
    }
    for (int n = 0; n < WIZ_LANES; n++) {
        if (!en[n] && serdes10g_lane_enabled(s, n)) {
            serdes10g_lane_log(s, n);
        }
    }
}

static void serdes10g_write16(TIJ7Serdes10GState *s, hwaddr offset,
                              uint16_t v)
{
    const Serdes10GReg *r = serdes10g_reg(offset);
    uint16_t *p = &s->regs[offset / 2];
    int ln;

    if (offset >= WIZ_BASE && offset < WIZ_END) {
        serdes10g_wiz_write16(s, offset, v, r);
        return;
    }
    if (serdes10g_por(s)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: write 0x%04"
                      HWADDR_PRIx " while WIZ POR_EN holds the SERDES in "
                      "reset: ignored\n", s->index, offset);
        return;
    }
    if (offset == PHY_REFCLK_DET_ISO_CTRL) {
        /* the start bit is write-only; the rest is status */
        if (v & REFCLK_DET_START) {
            serdes10g_refclk_det_start(s);
        }
        return;
    }
    ln = serdes10g_lane_of(offset, PHY_INTERRUPT_STS(0), 0x200);
    if (ln >= 0) {
        /* HW-VERIFY(serdes): writing 1 to an event bit of PHY_INTERRUPT_STS (PCS lane n + 24h) raises that lane's WIZ PHY_PWR_TIMEOUT raw interrupt bit (WIZ 440h bit n) and so the ESM0 input, and reading PHY_INTERRUPT_STS clears its event bits; TI: sheet 251 gives the PCS event bits and the WIZ PHY_PWR_TIMEOUT interrupt registers but not which PHY event the WIZ reports nor that a software write raises it; check: U-Boot or devmem2 on the EVM with SERDES0 out of reset: md.l 0x05060440 1, mw.w 0x0506D024 1, md.l 0x05060440 1: bit 0 newly set means the model is right; clear it by writing 1 to 0x05060444 (side effect: may raise an ESM0 event, inputs 156-159, if enabled there) */
        /* the event bits are writable to raise the timeout for a test */
        if (v & ~*p & INT_STS_EVENTS) {
            s->regs[WIZ_IRQ_RAW / 2] |= 1u << ln;
            serdes10g_update_irq(s);
        }
    }
    ln = serdes10g_lane_of(offset & ~2, PHY_PMA_ISO_DATA(0), 0x200);
    if (ln >= 0) {
        /* sheet 251 F01Ch: writable, and what is written goes out on tx_td */
        if (offset & 2) {
            s->pma_iso_td[ln] = (s->pma_iso_td[ln] & 0xffff) |
                                (uint32_t)(v & PMA_ISO_DATA_HI_MASK) << 16;
        } else {
            s->pma_iso_td[ln] = (s->pma_iso_td[ln] & ~0xffffu) | v;
        }
        return;
    }
    if (r && !r->rw && !r->w1ts && !r->w1tc) {
        if (v != *p) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: write 0x%04x "
                          "to read-only 0x%04" HWADDR_PRIx " ignored\n",
                          s->index, v, offset);
        }
        return;
    }
    serdes10g_log_once(s, offset);
    if (r) {
        v = (*p & ~r->rw) | (v & r->rw);
    }
    ln = serdes10g_lane_of(offset, PHY_PMA_ISO_XCVR_CTRL(0), 0x200);
    if (ln >= 0) {
        /* receiver detection starts when tx_rcv_detect_en rises */
        if (v & ~*p & XCVR_RCV_DETECT_EN) {
            s->rcvdet_start[ln] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        } else if (!(v & XCVR_RCV_DETECT_EN)) {
            s->rcvdet_start[ln] = -1;
        }
    }
    *p = v;
}

static void serdes10g_write(void *opaque, hwaddr offset, uint64_t value,
                            unsigned size)
{
    TIJ7Serdes10GState *s = opaque;

    trace_ti_j7_serdes10g_write(s->index, offset, value, size);
    serdes10g_write16(s, offset, value);
    if (size == 4) {
        serdes10g_write16(s, offset + 2, value >> 16);
    }
    serdes10g_lanes_update(s);
    serdes10g_pma_pwrst_update(s);
}

static const MemoryRegionOps serdes10g_ops = {
    .read = serdes10g_read,
    .write = serdes10g_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* Torrent: readw/writew; WIZ: 32-bit regmap (both measured). */
    .valid = {
        .min_access_size = 2,
        .max_access_size = 4,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 2,
        .max_access_size = 4,
    },
};

/*
 * DPTX PHY window (SERDES4 only, mapped by the SoC): Torrent's DP path
 * polls PMA_CMN_READY, PLLCLK_EN_ACK against PLLCLK_EN and
 * POWER_STATE_ACK against POWER_STATE_REQ (phy-cadence-torrent.c
 * l.1120-1216). The acks follow their requests while the PHY is out of
 * reset; everything else is stored.
 */
static uint64_t serdes10g_dptx_read(void *opaque, hwaddr offset,
                                    unsigned size)
{
    TIJ7Serdes10GState *s = opaque;
    bool on = serdes10g_phy_reset_n(s);
    uint32_t v;

    switch (offset) {
    case DPTX_PLLCLK_EN_ACK:
        v = on ? s->dptx[DPTX_PLLCLK_EN / 4] : 0;
        break;
    case DPTX_POWER_STATE_ACK:
        v = on ? s->dptx[DPTX_POWER_STATE_REQ / 4] : 0;
        break;
    case DPTX_PMA_CMN_READY:
        v = on;
        break;
    default:
        v = s->dptx[offset / 4];
        break;
    }
    trace_ti_j7_serdes10g_read(s->index, 0x10000 + offset, v, size);
    return v;
}

static void serdes10g_dptx_write(void *opaque, hwaddr offset,
                                 uint64_t value, unsigned size)
{
    TIJ7Serdes10GState *s = opaque;

    trace_ti_j7_serdes10g_write(s->index, 0x10000 + offset, value, size);
    switch (offset) {
    case DPTX_PLLCLK_EN_ACK:
    case DPTX_POWER_STATE_ACK:
    case DPTX_PMA_CMN_READY:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-serdes10g%u: write to "
                      "read-only DPTX register 0x%02" HWADDR_PRIx "\n",
                      s->index, offset);
        return;
    case DPTX_PLLCLK_EN:
    case DPTX_POWER_STATE_REQ:
        break;
    default:
        if (!test_and_set_bit(REG_NUM + offset / 4, s->logged)) {
            qemu_log_mask(LOG_UNIMP, "ti-j7-serdes10g%u: DPTX write 0x%02"
                          HWADDR_PRIx ": stored only (AUX, reset, voltage "
                          "settings have no effect)\n", s->index, offset);
        }
        break;
    }
    s->dptx[offset / 4] = value;
}

static const MemoryRegionOps serdes10g_dptx_ops = {
    .read = serdes10g_dptx_read,
    .write = serdes10g_dptx_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* Torrent's DPTX regmap: readl/writel (cdns_regmap_dptx_read). */
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

/* the next reset leaves the SERDES alone (a warm reset of the SoC) */
void ti_j7_serdes10g_next_reset_warm(TIJ7Serdes10GState *s)
{
    s->warm_next = true;
}

/* the next reset is a power-on after all (MCU_PORz): it resets the SERDES */
void ti_j7_serdes10g_next_reset_cold(TIJ7Serdes10GState *s)
{
    s->warm_next = false;
}

static void serdes10g_reset_hold(Object *obj, ResetType type)
{
    TIJ7Serdes10GState *s = TI_J7_SERDES10G(obj);

    if (s->warm_next) {
        /* 5.3.7.3 1e: kept, the monitor timer running on as it was */
        s->warm_next = false;
        return;
    }
    memset(s->regs, 0, sizeof(s->regs));
    for (int i = 0; i < ARRAY_SIZE(serdes10g_regs); i++) {
        s->regs[serdes10g_regs[i].offset / 2] = serdes10g_regs[i].reset;
    }
    memset(s->dptx, 0, sizeof(s->dptx));
    s->dptx[DPTX_AUX_CONFIG / 4] = DPTX_AUX_CONFIG_RESET;
    s->lane_req = 0;
    memset(s->lane_deadline, 0, sizeof(s->lane_deadline));
    memset(s->pma_iso_td, 0, sizeof(s->pma_iso_td));
    memset(s->pma_pwrst, 0, sizeof(s->pma_pwrst));
    serdes10g_timed_reset(s);
    timer_del(s->monitor);
}

static void serdes10g_reset_exit(Object *obj, ResetType type)
{
    serdes10g_update_irq(TI_J7_SERDES10G(obj));
}

static void serdes10g_init(Object *obj)
{
    TIJ7Serdes10GState *s = TI_J7_SERDES10G(obj);

    memory_region_init_io(&s->iomem, obj, &serdes10g_ops, s,
                          TYPE_TI_J7_SERDES10G, TI_J7_SERDES10G_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    memory_region_init_io(&s->dptx_iomem, obj, &serdes10g_dptx_ops, s,
                          TYPE_TI_J7_SERDES10G "-dptx",
                          TI_J7_SERDES10G_DPTX_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->dptx_iomem);
    /* PHY_PWR_TIMEOUT_LVL_0 (TRM SPRUJ52E table 12-195) */
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    s->logged = bitmap_new(REG_NUM + DPTX_REG_NUM);
    s->monitor = timer_new_ns(QEMU_CLOCK_VIRTUAL, serdes10g_monitor_expire,
                              s);
    /*
     * Test input (no register of TI's makes a lane hang): bit n set, PHY
     * lane n never completes a power state change, so the state change
     * monitor times out. Kept over a reset.
     */
    object_property_add_uint8_ptr(obj, "test-lane-stall", &s->test_lane_stall,
                                  OBJ_PROP_FLAG_READWRITE);
}

static void serdes10g_finalize(Object *obj)
{
    TIJ7Serdes10GState *s = TI_J7_SERDES10G(obj);

    g_free(s->logged);
    timer_free(s->monitor);
}

static int serdes10g_post_load(void *opaque, int version_id)
{
    serdes10g_update_irq(opaque);
    serdes10g_monitor_arm(opaque);
    return 0;
}

static bool serdes10g_warm_needed(void *opaque)
{
    return TI_J7_SERDES10G(opaque)->warm_next;
}

/* a warm reset requested and not yet done: the SERDES stays over it */
static const VMStateDescription vmstate_serdes10g_warm = {
    .name = TYPE_TI_J7_SERDES10G "/warm-next",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = serdes10g_warm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(warm_next, TIJ7Serdes10GState),
        VMSTATE_END_OF_LIST()
    },
};

static int serdes10g_pre_load(void *opaque)
{
    TI_J7_SERDES10G(opaque)->warm_next = false;  /* no subsection: none */
    return 0;
}

static const VMStateDescription vmstate_serdes10g = {
    .name = TYPE_TI_J7_SERDES10G,
    .pre_load = serdes10g_pre_load,
    .post_load = serdes10g_post_load,
    .version_id = 6,
    .minimum_version_id = 6,    /* 3: monitor; 4: tx_td; 5: PMA power;
                                   6: refclk / receiver detection */
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16_ARRAY(regs, TIJ7Serdes10GState, REG_NUM),
        VMSTATE_UINT32_ARRAY(dptx, TIJ7Serdes10GState, DPTX_REG_NUM),
        VMSTATE_UINT8(lane_req, TIJ7Serdes10GState),
        VMSTATE_UINT8(test_lane_stall, TIJ7Serdes10GState),
        VMSTATE_INT64_ARRAY(lane_deadline, TIJ7Serdes10GState, 4),
        VMSTATE_UINT32_ARRAY(pma_iso_td, TIJ7Serdes10GState, 4),
        VMSTATE_UINT8_ARRAY(pma_pwrst, TIJ7Serdes10GState, 4),
        VMSTATE_INT64(refclk_det_done, TIJ7Serdes10GState),
        VMSTATE_UINT8(refclk_det_found, TIJ7Serdes10GState),
        VMSTATE_INT64_ARRAY(rcvdet_start, TIJ7Serdes10GState, 4),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_serdes10g_warm,
        NULL
    },
};

static const Property serdes10g_properties[] = {
    DEFINE_PROP_UINT32("index", TIJ7Serdes10GState, index, 0),
    /* CTRL_MMR0 and its SERDESn_LN0_CTRL offset: the lane selects */
    DEFINE_PROP_LINK("ctrl-mmr", TIJ7Serdes10GState, ctrl_mmr,
                     TYPE_TI_K3_CTRLMMR, TIK3CtrlMmrState *),
    DEFINE_PROP_UINT32("ln-ctrl", TIJ7Serdes10GState, ln_ctrl, 0),
    /*
     * Board: the rate of the clock on the SERDES external refclk pins
     * (0: none), counted by the refclk detect and divided for the PMA's
     * timers.
     */
    DEFINE_PROP_UINT32("ext-refclk-hz", TIJ7Serdes10GState, ext_refclk_hz,
                       100000000),
};

static void serdes10g_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI J7 SERDES 10G (WIZ + Cadence Torrent)";
    for (int i = 0; i < ARRAY_SIZE(serdes10g_regs); i++) {
        serdes10g_idx[serdes10g_regs[i].offset / 2] = i + 1;
    }
    dc->vmsd = &vmstate_serdes10g;
    device_class_set_props(dc, serdes10g_properties);
    rc->phases.hold = serdes10g_reset_hold;
    rc->phases.exit = serdes10g_reset_exit;
}

static const TypeInfo serdes10g_info = {
    .name = TYPE_TI_J7_SERDES10G,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7Serdes10GState),
    .instance_init = serdes10g_init,
    .instance_finalize = serdes10g_finalize,
    .class_init = serdes10g_class_init,
};

static void serdes10g_register_types(void)
{
    type_register_static(&serdes10g_info);
}

type_init(serdes10g_register_types)
