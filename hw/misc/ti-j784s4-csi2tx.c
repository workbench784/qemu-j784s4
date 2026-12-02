/*
 * TI J784S4 camera output: CSI_TX_IF register model.
 *
 * One 64 KiB window per instance (TRM SPRUJ52E 12.7.3, Table 2-1):
 *   0x0000 the TI shim (TX_SHIM_VBUSP_MMR_CSI2TXIF_V2: ID, colour bar,
 *          CONTROL1, F2F delays, DMA context),
 *   0x4000 the Cadence CSI2TX v2 controller (VBUS2APB_WRAP_..._CSI2TX_V2),
 *   0x8000 the INTD (CP_INTD_CFG_INTD_CFG).
 * Its two ECC aggregators (0x02a38000/0x02a38400) are ti-k3-ecc-aggr
 * instances of their own (hw/arm/ti-j784s4-periph-ecc.c.inc).
 *
 * Registers, reset values and access types are generated from TI's
 * register workbook (sheet 75, CSI_TX_IF0) into
 * ti-j784s4-csi2tx-regs.c.inc by scripts/ti-csi2-gen-regs.py (mode tx).
 * The behaviour is TRM 12.7.3.4-5's: configuration mode (12.7.3.5.1),
 * soft reset (12.7.3.4.2), D-PHY lane status and ULPS (12.7.3.5.3,
 * 12.7.3.5.9-10), the colour bar generator on stream 1 (12.7.3.5.13)
 * with its frame start/end and line events (12.7.3.5.11), the interrupt
 * lines (12.7.3.4.4 Table 12-478), the ASF interrupt block and the INTD.
 * Stream 0 takes the CSI_RX_IF retransmit (loopback) frames the SoC
 * routes to it by CTRL_MMR0 CSI_RX_LOOPBACK (ti_j784s4_csi2tx_retransmit(),
 * TRM 5.5.6.3, 12.7.3.4.1), with the unselected-stream and retransmit
 * errors of the INTD (12.7.3.4.4); its PSI_L DMA path has no data source
 * in the model; nothing leaves on a D-PHY (DPHY_TX is not modelled).
 * Limits: docs/j784s4/blocks/camera/model.md.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-csi2tx.h"

typedef struct TIJ784S4CsiReg {
    uint32_t off;
    uint32_t cnt;
    uint32_t stride;
    uint32_t reset;
    uint32_t wmask;     /* R/W */
    uint32_t w1c;       /* R/W1TC */
    uint32_t w1s;       /* R/W1TS */
    uint32_t wo;        /* W: write-only trigger, reads 0 */
    uint32_t line;      /* sheet line */
    const char *name;
} TIJ784S4CsiReg;

#include "ti-j784s4-csi2tx-regs.c.inc"

/* Shim (sheet 076 lines 140-248) */
#define SHIM_COLOR_CNTL             0x0004
#define   COLOR_EN                  BIT(0)
#define   COLOR_DTYPE(v)            (((v) >> 8) & 0x7)
#define   COLOR_VCHNL(v)            (((v) >> 16) & 0xf)
#define SHIM_COLOR_PARAM            0x0008
#define   COLOR_IW(v)               ((v) & 0x1fff)
#define   COLOR_IH(v)               (((v) >> 16) & 0x1fff)
#define SHIM_COLOR_START_DELAY      0x000c
#define SHIM_COLOR_LINE_DELAY       0x0020
#define SHIM_COLOR_FRAME_DELAY      0x0024
#define SHIM_CONTROL1               0x002c
#define   CONTROL1_PIXEL_RESET      BIT(0)  /* 0 = reset, 1 = running */
#define   CONTROL1_STREAM0_IDLE     BIT(8)
#define   CONTROL1_STREAM1_IDLE     BIT(9)
#define   CONTROL1_STRM_SEL         BIT(16) /* stream 0: 0 DMA, 1 retransmit */

/* CSI2TX v2 (sheet 076 lines 249-868; TI Linux cdns-csi2tx.c:24-65) */
#define V2_STATUS                   0x4004
#define   STATUS_BYPASS             BIT(0)
#define   STATUS_SOFT_RESET         BIT(1)
#define   STATUS_CONFIGURATION      BIT(2)
#define   STATUS_SCRAMBLER          BIT(3)
#define   STATUS_FRAME_TX           BIT(4)
#define   STATUS_HS_MODE            BIT(5)
#define   STATUS_ULP_MODE           BIT(6)
#define   STATUS_RX_COMP            BIT(7)
#define V2_IRQ                      0x4008
#define   IRQ_FRAME_START(n)        BIT(0 + 8 * (n))
#define   IRQ_FRAME_END(n)          BIT(1 + 8 * (n))
#define   IRQ_LINE_START(n)         BIT(2 + 8 * (n))
#define   IRQ_LINE_END(n)           BIT(3 + 8 * (n))
#define   IRQ_DATA_FLOW_ERR(n)      BIT(5 + 8 * (n))
#define   IRQ_BYTE_COUNT_MISMATCH(n) BIT(6 + 8 * (n))
#define   IRQ_LINE_NUMBER_ERROR(n)  BIT(7 + 8 * (n))
#define V2_IRQ_MASK                 0x400c
#define V2_DPHY_IRQ                 0x4010
#define V2_DPHY_IRQ_MASK            0x4014
#define V2_TX_CONF                  0x4020
#define   TX_CONF_BYPASS            BIT(0)
#define   TX_CONF_SOFT_RESET        BIT(1)
#define   TX_CONF_CFG_REQ           BIT(2)
#define   TX_CONF_SCRAMBLER         BIT(3)
#define   TX_CONF_RX_COMP           BIT(4)
#define   TX_CONF_IRQ_ENABLE        BIT(31)
#define V2_DPHY_CFG                 0x4028
#define   DPHY_CFG_LANE_EN(i)       BIT(i)
#define   DPHY_CFG_CLK_EN           BIT(4)
#define   DPHY_CFG_MODE(v)          (((v) >> 8) & 3)
#define   DPHY_MODE_ULPS            0
#define   DPHY_CFG_NONCONT          BIT(10)
#define   DPHY_CFG_RESET_N          BIT(12)
#define V2_DPHY_CLK_WAKEUP          0x402c
#define V2_DPHY_ULPS_WAKEUP         0x4030
#define V2_DPHY_CFG1                0x4034
#define   CFG1_FORCE_STOP(i)        BIT(i)
#define V2_DPHY_STATUS              0x4038
#define   DPHY_ST_STOP(i)           BIT(i)          /* 4 = clock lane */
#define   DPHY_ST_ULPS_N(i)         BIT(8 + (i))    /* 12 = clock lane */
#define V2_DT_CFG(n)                (0x4080 + 8 * (n))
#define   DT_CFG_LINE_COUNT_EN      BIT(0)
#define   DT_CFG_DATA_TYPE(v)       (((v) >> 2) & 0x3f)
#define V2_DT_FORMAT(n)             (0x4084 + 8 * (n))
#define   DT_FMT_MAX_LINES(v)       ((v) & 0xffff)
#define   DT_FMT_BYTES_LINE(v)      ((v) >> 16)
#define V2_STREAM_IF_1_CFG          0x4104
#define   STREAM_IF_SLAVE_MODE      BIT(23)
#define V2_DEBUG_CFG                0x4d00
#define   DEBUG_DBG_EN              BIT(0)
#define V2_DEBUG_LN_FSM             0x4d04
#define   LN_START_HS_TRANS         BIT(4)
#define   LN_TRANS_ACTIVE           BIT(5)
#define   LN_NEW_BURST_ALLOWED      BIT(9)
#define V2_DEBUG_CLK_LN_FSM         0x4d08
#define   CLK_HS_MODE_REQ           BIT(4)
#define   CLK_ULPS_REQUEST          BIT(5)
#define   CLK_ULPS_WAKEUP_DONE      BIT(6)
#define   CLK_READY_HS              BIT(7)
#define   CLK_HS_MODE_ACTIVE        BIT(9)
#define   CLK_ULPS_MODE_ACTIVE      BIT(12)
#define   CLK_ULPS_ACTIVE           BIT(13)
#define V2_DEBUG_DATA_LN_FSM        0x4d0c
#define   DL_FSM_IDLE               0       /* TRM Table 12-480, in order */
#define   DL_FSM_ULPS_REQ           1
#define   DL_FSM_ULPS_ACTIVE        2
#define   DL_FSM_ULPS_EXIT          3
#define   DL_ULPS_REQ_SYNC          BIT(4)
#define   DL_HS_MODE_REQ_SYNC       BIT(5)
#define   DL_ULPS_ACTIVE_N_SHIFT    6
#define   DL_ULPS_WAKEUP_DONE       BIT(10)
#define   DL_TX_REQUEST_ESC         BIT(12)
#define   DL_TX_ULPS_ESC            BIT(13)
#define   DL_TX_ULPS_EXIT_ESC       BIT(14)
#define   DL_DATA_ULPS_ACTIVE       BIT(15)
#define   DL_ULPS_ACTIVE            BIT(16)
#define V2_DEBUG_PROT_FSM(n)        (0x4d10 + 4 * (n))
#define   PROT_PAYLOAD_FIFO_EMPTY   BIT(7)
#define   PROT_FRAME_VALID          BIT(11)
#define   PROT_DATA_TYPE_SHIFT      12
#define   PROT_VC_SHIFT             15
#define V2_ASF_INT_STATUS           0x4e00
#define V2_ASF_INT_RAW_STATUS       0x4e04
#define V2_ASF_INT_MASK             0x4e08
#define V2_ASF_INT_TEST             0x4e0c
#define V2_ASF_FATAL_SELECT         0x4e10
#define V2_ASF_SRAM_CORR_FAULT      0x4e20
#define V2_ASF_SRAM_UNCORR_FAULT    0x4e24
#define V2_ASF_SRAM_FAULT_STATS     0x4e28
#define   ASF_INT_ALL               0x7f
#define   ASF_SRAM_CORR_ERR         BIT(0)
#define   ASF_SRAM_UNCORR_ERR       BIT(1)

/* INTD (sheet 076 lines 869-917) */
#define INTD_ENABLE_LEVEL           0x8100
#define INTD_ENABLE_PULSE           0x8104
#define INTD_ENABLE_CLR_LEVEL       0x8300
#define INTD_ENABLE_CLR_PULSE       0x8304
#define INTD_STATUS_LEVEL           0x8500
#define INTD_STATUS_PULSE           0x8504
#define   INTD_RETRANS              BIT(0)  /* level/pulse_en_retrans */
#define   INTD_STRM_SEL             BIT(1)  /* level/pulse_en_strm_sel */
#define INTD_STATUS_CLR_LEVEL       0x8700
#define INTD_STATUS_CLR_PULSE       0x8704
#define INTD_VECTOR_LEVEL           0x8a80
#define INTD_VECTOR_PULSE           0x8a84
#define INTD_INTR_VECTOR            0x8014

/* The colour bar is pixel interface 1 (TRM 12.7.3.2: "Stream1"). */
#define CB_STREAM                   1
/* DMA or CSI_RX_IF retransmit: pixel interface 0 (TRM 12.7.3.2) */
#define RETX_STREAM                 0
/* CSI_TX_MAIN_CLK 500 MHz (TRM 12.7.3.4.3): the colour bar delays' unit */
#define MAIN_CLK_NS                 2
/* CSI_TX_ESC_CLK 20 MHz (TRM 12.7.3.4.3): the ULPS wakeup times' unit */
#define ESC_CLK_NS                  50

#define R(off) (s->regs[(off) / 4])

static const TIJ784S4CsiReg *csi_find(const TIJ784S4CsiReg *t, size_t n,
                                      hwaddr off)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].cnt == 1) {
            if (off == t[i].off) {
                return &t[i];
            }
        } else if (off >= t[i].off &&
                   off < t[i].off + t[i].cnt * t[i].stride &&
                   (off - t[i].off) % t[i].stride == 0) {
            return &t[i];
        }
    }
    return NULL;
}

/* The INTD's set and clear views share one register each. */
static hwaddr intd_store(hwaddr off)
{
    switch (off) {
    case INTD_ENABLE_CLR_LEVEL:
    case INTD_ENABLE_CLR_PULSE:
    case INTD_STATUS_CLR_LEVEL:
    case INTD_STATUS_CLR_PULSE:
        return off - 0x200;
    }
    return off;
}

/*
 * The D-PHY is ready for a frame when it is out of reset (DPHY_CFG
 * DPHY_RESET_N), the clock lane and data lane 0 are enabled and the
 * lanes are not in ULPS.  A frame offered while it is not is TRM's
 * "Frame/Line valid being asserted when the D-PHY is not ready"
 * (IRQ DATA_FLOW_ERR).
 */
static bool csi2tx_dphy_ready(TIJ784S4Csi2TxState *s)
{
    uint32_t cfg = R(V2_DPHY_CFG);

    return (cfg & DPHY_CFG_RESET_N) && (cfg & DPHY_CFG_CLK_EN) &&
           (cfg & DPHY_CFG_LANE_EN(0)) && !s->ulps;
}

/*
 * ULPS (TRM 12.7.3.5.10, DPHY_CFG DPHY_MODE "clock mode during Non
 * Continuous operation: 00 Ultra Low Power"): asked for while the D-PHY
 * is out of reset with its clock lane enabled, in non-continuous clock
 * mode, DPHY_MODE 00, and no frame pending.
 */
static bool csi2tx_ulps_request(TIJ784S4Csi2TxState *s)
{
    uint32_t cfg = R(V2_DPHY_CFG);

    return (cfg & DPHY_CFG_RESET_N) && (cfg & DPHY_CFG_CLK_EN) &&
           (cfg & DPHY_CFG_NONCONT) &&
           DPHY_CFG_MODE(cfg) == DPHY_MODE_ULPS && !s->frame_active;
}

/*
 * The lanes leave ULPS each after its own wakeup time (TRM 12.7.3.5.7
 * Table 12-480 DATA_LN_ULPS_EXIT "waiting for the time defined in the
 * CSI_TX_IF_DPHY_ULPS_WAKEUP register"; DPHY_CLK_WAKEUP "D-PHY clock lane
 * wakeup time").
 */
static bool csi2tx_clk_in_ulps(TIJ784S4Csi2TxState *s)
{
    return s->ulps && !s->ulps_clk_awake;
}

static bool csi2tx_dl_in_ulps(TIJ784S4Csi2TxState *s)
{
    return s->ulps && !s->ulps_dl_awake;
}

static void csi2tx_update(TIJ784S4Csi2TxState *s)
{
    uint32_t conf = R(V2_TX_CONF);
    uint32_t cfg = R(V2_DPHY_CFG), cfg1 = R(V2_DPHY_CFG1);
    uint32_t st = 0, dphy = 0;
    bool run = cfg & DPHY_CFG_RESET_N;
    /*
     * TRM 12.7.3.5.1 "During configuration mode, all interrupts are
     * disabled"; TX_CONF IRQ_ENABLE, DPHY_IRQ_MASK "enables interrupt
     * generation when [the] source signal is set and interrupts are
     * enabled".
     */
    bool irq_en = (conf & TX_CONF_IRQ_ENABLE) && !s->cfg_active;
    uint32_t core = (R(V2_IRQ) & R(V2_IRQ_MASK)) |
                    (R(V2_DPHY_IRQ) & R(V2_DPHY_IRQ_MASK));
    uint32_t lvl = R(INTD_STATUS_LEVEL) & R(INTD_ENABLE_LEVEL);
    uint32_t pls = R(INTD_STATUS_PULSE) & R(INTD_ENABLE_PULSE);
    /* ASF_INT_STATUS: the raw status where the mask bit is clear */
    uint32_t asf = R(V2_ASF_INT_RAW_STATUS) & ~R(V2_ASF_INT_MASK) &
                   ASF_INT_ALL;
    uint32_t sel = R(V2_ASF_FATAL_SELECT);

    /* STATUS (sheet 076 line 267): the flags of TX_CONF and the state */
    st |= (conf & TX_CONF_BYPASS) ? STATUS_BYPASS : 0;
    st |= (conf & TX_CONF_SOFT_RESET) ? STATUS_SOFT_RESET : 0;
    st |= s->cfg_active ? STATUS_CONFIGURATION : 0;
    st |= (conf & TX_CONF_SCRAMBLER) ? STATUS_SCRAMBLER : 0;
    st |= s->frame_active ? STATUS_FRAME_TX | STATUS_HS_MODE : 0;
    st |= s->ulps ? STATUS_ULP_MODE : 0;
    st |= (conf & TX_CONF_RX_COMP) ? STATUS_RX_COMP : 0;
    R(V2_STATUS) = st;

    /*
     * DPHY_STATUS (TRM 12.7.3.5.9: "based on the active enabled lane
     * configuration"): a lane that is disabled, or a D-PHY in reset,
     * shows the reset value (stop state, not ULPS); an enabled lane
     * leaves stop state for HS while a frame is sent (a data lane not if
     * DPHY_CFG1 FORCE_STOP_MODE holds it) and shows ULPS while the lanes
     * are in ULPS.
     */
    /* HW-VERIFY(csi-tx): DPHY_STATUS of a disabled lane, or with DPHY_RESET_N = 0, reads stop state 1 and ULPS_ACTIVE_N 1 (the sheet's reset value 1F1Fh), and an enabled lane reads stop state 0 only while a frame is sent; TI: TRM 12.7.3.5.9 says the bits follow the PPI inputs "based on the active enabled lane configuration", not what a disabled lane shows; check: on an EVM with CSI_TX_IF0 powered, read 0x04404038 with DPHY_CFG 0x04404028 = 0 (expect 0x1F1F), then with 0x1F1F written to DPHY_CFG (lanes, clock, reset released) and no stream running (expect 0x1F1F) */
    for (int i = 0; i <= 4; i++) {
        bool en = cfg & (i == 4 ? DPHY_CFG_CLK_EN : DPHY_CFG_LANE_EN(i));
        bool stop = true, ulps_n = true;

        if (run && en) {
            if (i == 4 ? csi2tx_clk_in_ulps(s) : csi2tx_dl_in_ulps(s)) {
                stop = false;
                ulps_n = false;
            } else if (s->frame_active &&
                       (i == 4 || !(cfg1 & CFG1_FORCE_STOP(i)))) {
                stop = false;
            }
        }
        dphy |= (stop ? DPHY_ST_STOP(i) : 0) | (ulps_n ? DPHY_ST_ULPS_N(i) : 0);
    }
    R(V2_DPHY_STATUS) = dphy;

    /* CONTROL1 STREAMn_IDLE: stream 1 busy during a colour bar frame */
    R(SHIM_CONTROL1) |= CONTROL1_STREAM0_IDLE | CONTROL1_STREAM1_IDLE;
    if (s->frame_active) {
        R(SHIM_CONTROL1) &= ~CONTROL1_STREAM1_IDLE;
    }

    R(INTD_VECTOR_LEVEL) = lvl;
    R(INTD_VECTOR_PULSE) = pls;
    /* HW-VERIFY(csi): the CSI_TX_IF INTD_CFG_INTR_VECTOR_REG reads the input number (the bit of the level/pulse ENABLE and STATUS registers) of the lowest STATUS & ENABLE bit over the level and pulse sets, 0 when none (as the CSI_RX_IF, DMPAC and CPSW INTD models read theirs); TI: sheet 76 gives only "Interrupt Vector Register", R, reset 0; check: with CSI_TX_IF0 powered write 2 to 0x04408100 (level enable bit 1) and 2 to 0x04408500 (level status set), then read 0x04408014: 1 means the model is right; clear with 2 to 0x04408700 */
    R(INTD_INTR_VECTOR) = (lvl | pls) ? ctz32(lvl | pls) : 0;

    /* HW-VERIFY(csi-tx): CSI_INTERRUPT is (IRQ & IRQ_MASK) | (DPHY_IRQ & DPHY_IRQ_MASK) gated by TX_CONF IRQ_ENABLE and off in configuration mode, and CSI_LEVEL is the INTD's level and pulse vectors (STATUS & ENABLE: the retransmit and unselected-stream errors); TI: TRM 12.7.3.4.4 Table 12-478 lists IRQ_MASK and DPHY_IRQ_MASK for both lines and describes CSI_LEVEL as the retransmit / unselected stream error interrupt (the INTD's two sources), and 12.7.3.5.1 says all interrupts are disabled in configuration mode; check: on an EVM with CSI_TX_IF0 powered, write 3 to INTD 0x04408100 and 0x04408500, then read GICD_ISPENDR5 0x01800214: bit 21 (INTID 181, CSI_LEVEL) means the model is right, bit 20 (INTID 180) means the INTD feeds CSI_INTERRUPT; clear with 3 to 0x04408700 */
    qemu_set_irq(s->irq[TI_CSI2TX_IRQ_INTERRUPT], irq_en && core);
    qemu_set_irq(s->irq[TI_CSI2TX_IRQ_LEVEL], (lvl | pls) != 0);
    /* TRM Table 12-478: any ASF_INT_STATUS bit, fatal or not by SELECT */
    qemu_set_irq(s->irq[TI_CSI2TX_IRQ_FATAL], (asf & sel) != 0);
    qemu_set_irq(s->irq[TI_CSI2TX_IRQ_NONFATAL], (asf & ~sel) != 0);
}

/* ---- ULPS ---- */

static void csi2tx_ulps_eval(TIJ784S4Csi2TxState *s)
{
    if (csi2tx_ulps_request(s)) {
        /* entry: the lanes are in stop state and idle, enter at once */
        timer_del(s->ulps_timer);
        s->ulps_exiting = false;
        s->ulps = true;
        s->ulps_clk_awake = false;
        s->ulps_dl_awake = false;
        s->ulps_clk_done = false;
        s->ulps_dl_done = false;
    } else if (s->ulps && !s->ulps_exiting) {
        /*
         * Exit: the clock lane stays in ULPS for DPHY_CLK_WAKEUP, the data
         * lanes for DPHY_ULPS_WAKEUP, in CSI_TX_ESC_CLK cycles (sheet 076
         * lines 400, 404; TRM 12.7.3.5.7 DATA_LN_ULPS_EXIT).
         */
        /* HW-VERIFY(csi-tx): on ULPS exit the clock lane reads ULPS (DPHY_STATUS ULPS_ACTIVE_N_CLK 0, STOPSTATE_CLK 0) until DPHY_CLK_WAKEUP escape clocks have passed and the data lanes until DPHY_ULPS_WAKEUP have, each on its own, STATUS ULP_MODE_ACTIVE until both; DEBUG_DATA_LN_FSM ULPS_WAKEUP_COUNT_DONE_DL and DEBUG_CLK_LN_FSM ULPS_WAKEUP_COUNT_DONE_CL read 1 from their count's end until the next ULPS request; TI: sheet 076 DPHY_CLK_WAKEUP "D-PHY clock lane wakeup time in ppi_tx_esc_clk cycles", DPHY_ULPS_WAKEUP the data lanes', TRM 12.7.3.5.7 Table 12-480 DATA_LN_ULPS_EXIT "waiting for the time defined in the CSI_TX_IF_DPHY_ULPS_WAKEUP register", the DEBUG fields "wakeup counter expired", not when the PPI's ulps_active_not rises or how long the expired flags hold; check: on an EVM with CSI_TX_IF0 powered and DEBUG_CFG 0x04404D00 = 1, DPHY_CLK_WAKEUP 0x0440402C = 0xFFFF, DPHY_ULPS_WAKEUP 0x04404030 = 0x10, DPHY_CFG 0x04404028 = 0x141F (ULPS), then 0x161F (exit): after ~10 us read DPHY_STATUS 0x04404038 (model: 0x0F0F, data lanes out, clock lane in ULPS) and DEBUG_DATA_LN_FSM 0x04404D0C (model: 0x7C0, IDLE with DONE_DL), after 3.3 ms 0x1F1F */
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

        s->ulps_exiting = true;
        s->ulps_clk_due = now + (int64_t)(R(V2_DPHY_CLK_WAKEUP) & 0xffff) *
                                ESC_CLK_NS;
        s->ulps_dl_due = now + (int64_t)(R(V2_DPHY_ULPS_WAKEUP) & 0xffff) *
                               ESC_CLK_NS;
        timer_mod(s->ulps_timer, MIN(s->ulps_clk_due, s->ulps_dl_due));
    }
}

static void csi2tx_ulps_tick(void *opaque)
{
    TIJ784S4Csi2TxState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!s->ulps_exiting) {
        return;
    }
    if (now >= s->ulps_clk_due && !s->ulps_clk_awake) {
        s->ulps_clk_awake = true;
        s->ulps_clk_done = true;
    }
    if (now >= s->ulps_dl_due && !s->ulps_dl_awake) {
        s->ulps_dl_awake = true;
        s->ulps_dl_done = true;
    }
    if (s->ulps_clk_awake && s->ulps_dl_awake) {
        s->ulps_exiting = false;
        s->ulps = false;
        csi2tx_ulps_eval(s);    /* asked for again meanwhile: back in */
    } else {
        timer_mod(s->ulps_timer, s->ulps_clk_awake ? s->ulps_dl_due
                                                   : s->ulps_clk_due);
    }
    csi2tx_update(s);
}

/* ---- the colour bar generator (stream 1) ---- */

static bool csi2tx_cb_can_run(TIJ784S4Csi2TxState *s)
{
    return (R(SHIM_COLOR_CNTL) & COLOR_EN) && !s->cfg_active &&
           !(R(V2_TX_CONF) & TX_CONF_SOFT_RESET) &&
           (R(SHIM_CONTROL1) & CONTROL1_PIXEL_RESET);
}

static int64_t csi2tx_line_ns(TIJ784S4Csi2TxState *s)
{
    /*
     * COLOR_LINE_DELAY: main clock cycles from line start to the next
     * line start; a line takes at least one cycle per pixel (the
     * model's floor, so that a zero delay still moves time).
     */
    uint32_t px = COLOR_IW(R(SHIM_COLOR_PARAM)) + 1;

    return (int64_t)MAX(R(SHIM_COLOR_LINE_DELAY), px) * MAIN_CLK_NS;
}

static void csi2tx_cb_stop(TIJ784S4Csi2TxState *s)
{
    timer_del(s->cb_timer);
    s->cb_armed = false;
    s->frame_active = false;
}

/* Arm the first frame start: COLOR_START_DELAY after enabling. */
static void csi2tx_cb_eval(TIJ784S4Csi2TxState *s)
{
    if (!csi2tx_cb_can_run(s)) {
        if (s->cb_armed || s->frame_active) {
            csi2tx_cb_stop(s);
        }
        return;
    }
    if (!s->cb_armed) {
        s->cb_armed = true;
        timer_mod(s->cb_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)R(SHIM_COLOR_START_DELAY) * MAIN_CLK_NS);
    }
}

/*
 * One timer event per frame start and one per frame end; the line events
 * of the lines in between are latched together (the IRQ bits are sticky
 * flags, so what software reads at frame end is the same).
 */
static void csi2tx_cb_tick(void *opaque)
{
    TIJ784S4Csi2TxState *s = opaque;
    int n = CB_STREAM;
    uint32_t param = R(SHIM_COLOR_PARAM);
    uint32_t lines = COLOR_IH(param) + 1;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t line_ns = csi2tx_line_ns(s);
    /* the colour bar's data type is the DTn_CFG its DTYPE selects */
    uint32_t dsel = COLOR_DTYPE(R(SHIM_COLOR_CNTL));
    bool slave = R(V2_STREAM_IF_1_CFG) & STREAM_IF_SLAVE_MODE;
    /*
     * COLOR_FRAME_DELAY: main clock cycles from the last line start to
     * the next frame start (at least one line time, as above).
     */
    int64_t gap_ns = MAX((int64_t)R(SHIM_COLOR_FRAME_DELAY) * MAIN_CLK_NS,
                         line_ns);

    if (!csi2tx_cb_can_run(s)) {
        csi2tx_cb_stop(s);
        csi2tx_update(s);
        return;
    }
    if (!s->frame_active) {
        if (!csi2tx_dphy_ready(s)) {
            R(V2_IRQ) |= IRQ_DATA_FLOW_ERR(n);
            timer_mod(s->cb_timer, now + lines * line_ns + gap_ns);
        } else {
            /* STREAM_IF_1 SLAVE_MODE suppresses its FS/FE packets */
            s->frame_active = true;
            R(V2_IRQ) |= (slave ? 0 : IRQ_FRAME_START(n)) |
                         IRQ_LINE_START(n);
            timer_mod(s->cb_timer, now + lines * line_ns);
        }
        csi2tx_update(s);
        return;
    }

    /* frame end */
    {
        uint32_t dtcfg = R(V2_DT_CFG(dsel));
        uint32_t fmt = R(V2_DT_FORMAT(dsel));
        /* YUV422 8-bit, the colour bar's format (TRM 12.7.3.5.13) */
        uint32_t bytes = (COLOR_IW(param) + 1) * 2;

        R(V2_IRQ) |= IRQ_LINE_START(n) | IRQ_LINE_END(n) |
                     (slave ? 0 : IRQ_FRAME_END(n));
        /* HW-VERIFY(csi-tx): at frame end the CSI2TX flags LINE_NUMBER_ERROR when the selected DTn_CFG has LINE_COUNT_EN and the frame's line count differs from DTn_FORMAT MAX_LINE_NUMBER, and BYTE_COUNT_MISMATCH when a line's byte count differs from DTn_FORMAT BYTES_LINE_NUMBER; TI: sheet 076 IRQ and DTn_CFG / DTn_FORMAT field names only ("line number error", "byte count mismatch occurred", "Max Line Number", "Bytes Per Line"), no rule; check: on an EVM run the colour bar (COLOR_PARAM 0x00010003: 2 lines of 4 pixels, DTYPE 0) with DT0_FORMAT 0x00080002 (expect no error bits in IRQ 0x04404008 bits 14-15), then 0x00640001 with DT0_CFG LINE_COUNT_EN set (expect bits 14 and 15) */
        if ((dtcfg & DT_CFG_LINE_COUNT_EN) &&
            DT_FMT_MAX_LINES(fmt) != lines) {
            R(V2_IRQ) |= IRQ_LINE_NUMBER_ERROR(n);
        }
        if (DT_FMT_BYTES_LINE(fmt) != bytes) {
            R(V2_IRQ) |= IRQ_BYTE_COUNT_MISMATCH(n);
        }
        s->frame_active = false;
        s->frames++;
        if (s->cfg_pending) {
            /* TRM 12.7.3.5.1: the pending config mode starts once the frame ends */
            s->cfg_pending = false;
            s->cfg_active = true;
            csi2tx_cb_stop(s);
        } else {
            timer_mod(s->cb_timer, now - line_ns + gap_ns);
        }
        csi2tx_ulps_eval(s);
        csi2tx_update(s);
    }
}

/* ---- stream 0: the CSI_RX_IF retransmit (loopback) path ---- */

/*
 * A frame the CSI_RX_IF selected by CTRL_MMR0 CSI_RX_LOOPBACK retransmits
 * (its Stream1 loopback output, TRM 12.7.1.3.1; the SoC routes it, TRM
 * 5.5.6.3).  TRM 12.7.3.4.4 Table 12-478: "Unselected stream error. An
 * unselected DMA path or CSI_RX_IF loopback path is sending data when not
 * selected": with CONTROL1 STRM_SEL 0 (DMA) the frame raises the INTD's
 * strm_sel source and is not sent.  "Retransmit error": a frame that
 * reached the loopback with a packet error (@bad) raises the INTD's
 * retrans source.  A selected whole frame (@whole: the stream output it;
 * one a packet error stopped is not) is sent on stream 0 as the colour
 * bar's are on stream 1: frame start/end and line events in IRQ, or
 * DATA_FLOW_ERR while the D-PHY is not ready (12.7.3.5.11); the whole
 * frame at one instant, as the CSI_RX_IF's source sends it.
 */
/* HW-VERIFY(csi-tx): a CSI_RX_IF loopback frame is sent on CSI_TX_IF stream 0 only with CONTROL1 STRM_SEL 1, TX_CONF RX_COMPATIBILITY_MODE (bit 4) 1, the controller out of configuration mode and soft reset, and CONTROL1 PIXEL_RESET 1; with STRM_SEL 0 it sets INTD STATUS_LEVEL/PULSE bit 1 (strm_sel) and nothing is sent; a frame received with a packet error sets bit 0 (retrans); TI: TRM 12.7.3.4.4 Table 12-478 (retransmit error, unselected stream error "an unselected DMA path or CSI_RX_IF loopback path is sending data when not selected"), 12.7.3.2.1 ("compatibility mode must be used in Stream0 when retransmitting from CSI_RX_IF", not what happens without it), sheet 076 CONTROL1 STRM_SEL "dma versus retransmit interface mux", the INTD bit names only; check: on an EVM stream TI's OV5640 overlay on CSI_RX_IF2 with CSI_RX_IF2 STREAM1 started (0x04524200 = 1, 0x04524208 = 0x1e), CSI_RX_LOOPBACK 0x001043f0 = 0xa, CSI_TX_IF0 configured as the colour bar test but COLOR_CNTL 0: with CONTROL1 0x0440002c = 0x1 read INTD 0x04408500 (bit 1 expected), then CONTROL1 = 0x10001 and TX_CONF 0x04404020 bit 4 set: IRQ 0x04404008 bits 0-1 (stream 0 frame start/end) expected */
void ti_j784s4_csi2tx_retransmit(TIJ784S4Csi2TxState *s, bool whole,
                                 bool bad)
{
    int n = RETX_STREAM;

    if (!(R(SHIM_CONTROL1) & CONTROL1_STRM_SEL)) {
        R(INTD_STATUS_LEVEL) |= INTD_STRM_SEL;
        R(INTD_STATUS_PULSE) |= INTD_STRM_SEL;
        csi2tx_update(s);
        return;
    }
    if (bad) {
        R(INTD_STATUS_LEVEL) |= INTD_RETRANS;
        R(INTD_STATUS_PULSE) |= INTD_RETRANS;
    }
    if (whole && !s->cfg_active && !(R(V2_TX_CONF) & TX_CONF_SOFT_RESET) &&
        (R(V2_TX_CONF) & TX_CONF_RX_COMP) &&
        (R(SHIM_CONTROL1) & CONTROL1_PIXEL_RESET)) {
        if (!csi2tx_dphy_ready(s)) {
            R(V2_IRQ) |= IRQ_DATA_FLOW_ERR(n);
        } else {
            R(V2_IRQ) |= IRQ_FRAME_START(n) | IRQ_LINE_START(n) |
                         IRQ_LINE_END(n) | IRQ_FRAME_END(n);
        }
    }
    csi2tx_update(s);
}

/* ---- TX_CONF: configuration mode and soft reset ---- */

static void csi2tx_tx_conf(TIJ784S4Csi2TxState *s, uint32_t old)
{
    uint32_t v = R(V2_TX_CONF);

    if (v & TX_CONF_CFG_REQ) {
        if (!s->cfg_active) {
            if (s->frame_active) {
                s->cfg_pending = true;
            } else {
                s->cfg_active = true;
                csi2tx_cb_stop(s);
            }
        }
    } else {
        s->cfg_pending = false;
        if (s->cfg_active) {
            /*
             * Exit; TRM 12.7.3.5.1 "A mandatory assertion of soft reset
             * occurs following the de-assertion of CONFIGURATION_REQUEST":
             * the protocol state restarts (the colour bar from its
             * START_DELAY, below).
             */
            s->cfg_active = false;
            csi2tx_cb_stop(s);
        }
    }
    if ((v & TX_CONF_SOFT_RESET) && !(old & TX_CONF_SOFT_RESET)) {
        /* HW-VERIFY(csi-tx): TX_CONF SOFT_RESET_REQUEST is a level: while it is 1 STATUS SOFT_RESET_ACTIVE reads 1, any frame in progress is dropped and no frame starts, and the registers keep their values; TI: TRM 12.7.3.4.2 "A software reset is triggered by configuring ... SOFT_RESET_REQUEST ... for protocol reset and/or module reset", sheet 076 STATUS SOFT_RESET_ACTIVE "soft reset is active", not when it ends or what it clears; check: on an EVM write 0x2 to TX_CONF 0x04404020, read STATUS 0x04404004 (bit 1) and a written DT0_FORMAT 0x04404084, then write 0 and read STATUS again */
        csi2tx_cb_stop(s);
        s->cfg_pending = false;
    }
}

/* ---- ASF SRAM faults from the ECC aggregators ---- */

/*
 * TRM 12.7.3.4.4 Table 12-478: the CORR_LEVEL / UNCORR_LEVEL events are
 * "Interrupt on internal FIFO RAM", status ASF_SRAM_CORR_FAULT_STATUS /
 * ASF_SRAM_UNCORR_FAULT_STATUS, mask ASF_INT_MASK: an error the ECC
 * wrapper of a CSI_TX_IF RAM detects is also the ASF's asf_sram_corr_fault
 * / asf_sram_uncorr_fault input ("These fields are updated whenever
 * asf_sram_corr_fault input is active", sheet 076).
 */
/* HW-VERIFY(csi-tx): an error the ECC wrapper of a CSI_TX_IF RAM logs (aggregator CSI_TX_IFn_ECC_AGGR endpoints 1-2, CSI_TX_IFn_ECC_AGGR_BYTE endpoints 0-1) is also the ASF's SRAM fault: SEC sets ASF_INT_RAW_STATUS ASF_SRAM_CORR_ERR, loads ASF_SRAM_CORR_FAULT_STATUS and counts ASF_SRAM_FAULT_STATS (saturating at FFFFh), DED sets ASF_SRAM_UNCORR_ERR and loads ASF_SRAM_UNCORR_FAULT_STATUS; FAULT_INST is the endpoint number (main aggregator 1-2, byte aggregator 3 + endpoint: 3-4) and FAULT_ADDR the RAM row; TI: TRM 12.7.3.4.4 Table 12-478 gives ASF_SRAM_CORR/UNCORR_FAULT_STATUS as the status of the CORR_LEVEL / UNCORR_LEVEL "Interrupt on internal FIFO RAM" events, sheet 076 "Last SRAM instance / address that generated fault", no instance numbering; check: on an EVM with CSI_TX_IF0 powered, ECC aggregator 0x02A38000 VECTOR (0x08) = 1, ECC_ERR_CTRL1 (0x18) = 5, ECC_CTRL (0x14) = 0x14B (force SEC once, check on), then read 0x04404E04 (bit 0) and 0x04404E20 (model: 0x01000005) */
static void csi2tx_sram_fault(TIJ784S4Csi2TxState *s, unsigned inst,
                              uint32_t row, bool ded)
{
    uint32_t v = (inst & 0xff) << 24 | (row & 0xffffff);

    if (ded) {
        R(V2_ASF_SRAM_UNCORR_FAULT) = v;
        R(V2_ASF_INT_RAW_STATUS) |= ASF_SRAM_UNCORR_ERR;
    } else {
        R(V2_ASF_SRAM_CORR_FAULT) = v;
        R(V2_ASF_INT_RAW_STATUS) |= ASF_SRAM_CORR_ERR;
        /* the count stops at 0xffff */
        if ((R(V2_ASF_SRAM_FAULT_STATS) & 0xffff) < 0xffff) {
            R(V2_ASF_SRAM_FAULT_STATS)++;
        }
    }
    csi2tx_update(s);
}

void ti_j784s4_csi2tx_ecc_error(void *opaque, unsigned ram, uint32_t row,
                                bool ded)
{
    csi2tx_sram_fault(TI_J784S4_CSI2TX(opaque), ram, row, ded);
}

void ti_j784s4_csi2tx_byte_ecc_error(void *opaque, unsigned ram,
                                     uint32_t row, bool ded)
{
    csi2tx_sram_fault(TI_J784S4_CSI2TX(opaque), 3 + ram, row, ded);
}

/* ---- register access ---- */

static uint32_t csi2tx_debug(TIJ784S4Csi2TxState *s, hwaddr off)
{
    uint32_t dphy = R(V2_DPHY_STATUS);

    /* DEBUG_CFG DBG_EN 0: the other DEBUG registers read 0 */
    if (!(R(V2_DEBUG_CFG) & DEBUG_DBG_EN)) {
        return 0;
    }
    switch (off) {
    case V2_DEBUG_LN_FSM:
        return s->frame_active ? LN_START_HS_TRANS | LN_TRANS_ACTIVE
                               : LN_NEW_BURST_ALLOWED;
    case V2_DEBUG_CLK_LN_FSM:
        return (s->frame_active ? CLK_HS_MODE_REQ | CLK_READY_HS |
                                  CLK_HS_MODE_ACTIVE : 0) |
               (csi2tx_ulps_request(s) ? CLK_ULPS_REQUEST : 0) |
               (s->ulps ? CLK_ULPS_MODE_ACTIVE : 0) |
               (csi2tx_clk_in_ulps(s) ? CLK_ULPS_ACTIVE : 0) |
               (s->ulps_clk_done ? CLK_ULPS_WAKEUP_DONE : 0);
    case V2_DEBUG_DATA_LN_FSM: {
        /*
         * The data lane FSM of TRM 12.7.3.5.7 (Table 12-480): ULPS_ACTIVE
         * while the request holds, ULPS_EXIT for the data lanes' wakeup
         * time, IDLE otherwise (the model's PPI confirms ULPS at once, so
         * ULPS_REQ is never seen); TxRequestEsc / TxUlpsEsc to the D-PHY
         * while the data lanes are in ULPS, TxUlpsExit while they wake.
         */
        /* HW-VERIFY(csi-tx): DEBUG_DATA_LN_FSM ULPS_DATA_LANE_FSM encodes Table 12-480's states in the table's order (0 IDLE, 1 ULPS_REQ, 2 ULPS_ACTIVE, 3 ULPS_EXIT), TX_REQUEST_ESC and TX_ULPS_ESC read 1 from ULPS entry to the end of the data lanes' wakeup, TX_ULPS_EXIT_ESC during that wakeup, HS_MODE_REQ_SYNC while a frame is sent; TI: TRM 12.7.3.5.7 names the states without values, sheet 076 gives the field names only; check: on an EVM with DEBUG_CFG 0x04404D00 = 1 and DPHY_CFG 0x04404028 = 0x141F (ULPS), read 0x04404D0C: 0x1B012 expected by the model */
        bool dl = csi2tx_dl_in_ulps(s);
        uint32_t st = !s->ulps ? DL_FSM_IDLE :
                      !s->ulps_exiting ? DL_FSM_ULPS_ACTIVE :
                      dl ? DL_FSM_ULPS_EXIT : DL_FSM_IDLE;

        return st | (((dphy >> 8) & 0xf) << DL_ULPS_ACTIVE_N_SHIFT) |
               (csi2tx_ulps_request(s) ? DL_ULPS_REQ_SYNC : 0) |
               (s->frame_active ? DL_HS_MODE_REQ_SYNC : 0) |
               (s->ulps_dl_done ? DL_ULPS_WAKEUP_DONE : 0) |
               (dl ? DL_TX_REQUEST_ESC | DL_TX_ULPS_ESC |
                     DL_DATA_ULPS_ACTIVE : 0) |
               (dl && s->ulps_exiting ? DL_TX_ULPS_EXIT_ESC : 0) |
               (dl && csi2tx_clk_in_ulps(s) ? DL_ULPS_ACTIVE : 0);
    }
    default: {
        int n = (off - V2_DEBUG_PROT_FSM(0)) / 4;
        uint32_t cntl = R(SHIM_COLOR_CNTL);

        if (n == CB_STREAM && s->frame_active) {
            return PROT_FRAME_VALID |
                   (COLOR_DTYPE(cntl) << PROT_DATA_TYPE_SHIFT) |
                   ((COLOR_VCHNL(cntl) >> 2) << PROT_VC_SHIFT);
        }
        return PROT_PAYLOAD_FIFO_EMPTY;
    }
    }
}

static uint64_t csi2tx_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4Csi2TxState *s = opaque;
    const TIJ784S4CsiReg *r = csi_find(ti_csi2tx_regs,
                                       ARRAY_SIZE(ti_csi2tx_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of unknown offset 0x%"
                      HWADDR_PRIx "\n", __func__, off);
        return 0;
    }
    if (off == V2_ASF_INT_STATUS) {
        return R(V2_ASF_INT_RAW_STATUS) & ~R(V2_ASF_INT_MASK) & ASF_INT_ALL;
    }
    if (off >= V2_DEBUG_LN_FSM && off <= V2_DEBUG_PROT_FSM(3)) {
        return csi2tx_debug(s, off);
    }
    return s->regs[intd_store(off) / 4] & ~r->wo;
}

static void csi2tx_write(void *opaque, hwaddr off, uint64_t val,
                         unsigned size)
{
    TIJ784S4Csi2TxState *s = opaque;
    const TIJ784S4CsiReg *r = csi_find(ti_csi2tx_regs,
                                       ARRAY_SIZE(ti_csi2tx_regs), off);
    uint32_t v = val, old;
    hwaddr st = intd_store(off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of unknown offset 0x%"
                      HWADDR_PRIx "\n", __func__, off);
        return;
    }
    old = s->regs[st / 4];

    switch (off) {
    case V2_ASF_INT_STATUS:
    case V2_ASF_INT_RAW_STATUS:
        /* a write to the raw or the masked status clears the bit in both */
        R(V2_ASF_INT_RAW_STATUS) &= ~(v & ASF_INT_ALL);
        break;
    case V2_ASF_INT_TEST:
        /* sets the event once, in the raw and masked status alike */
        R(V2_ASF_INT_RAW_STATUS) |= v & ASF_INT_ALL;
        break;
    case V2_ASF_SRAM_FAULT_STATS:
        /* any write by software clears the whole register */
        R(V2_ASF_SRAM_FAULT_STATS) = 0;
        break;
    default:
        {
            uint32_t nv = (old & ~r->wmask) | (v & r->wmask);

            nv &= ~(v & r->w1c);
            nv |= v & r->w1s;
            s->regs[st / 4] = nv;
        }
        break;
    }

    if (off == V2_TX_CONF) {
        csi2tx_tx_conf(s, old);
    }
    csi2tx_ulps_eval(s);
    csi2tx_cb_eval(s);
    csi2tx_update(s);
}

static const MemoryRegionOps csi2tx_ops = {
    .read = csi2tx_read,
    .write = csi2tx_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void csi2tx_reset(DeviceState *dev)
{
    TIJ784S4Csi2TxState *s = TI_J784S4_CSI2TX(dev);

    memset(s->regs, 0, sizeof(s->regs));
    for (size_t i = 0; i < ARRAY_SIZE(ti_csi2tx_regs); i++) {
        const TIJ784S4CsiReg *t = &ti_csi2tx_regs[i];

        for (uint32_t j = 0; j < t->cnt; j++) {
            s->regs[(t->off + j * t->stride) / 4] = t->reset;
        }
    }
    timer_del(s->cb_timer);
    timer_del(s->ulps_timer);
    /* TRM 12.7.3.5.1: "Configuration mode is the default state after reset" */
    s->cfg_active = true;
    s->cfg_pending = false;
    s->frame_active = false;
    s->cb_armed = false;
    s->ulps = false;
    s->ulps_exiting = false;
    s->ulps_clk_awake = false;
    s->ulps_dl_awake = false;
    s->ulps_clk_done = false;
    s->ulps_dl_done = false;
    s->ulps_clk_due = 0;
    s->ulps_dl_due = 0;
    s->frames = 0;
    csi2tx_update(s);
}

static void csi2tx_init(Object *obj)
{
    TIJ784S4Csi2TxState *s = TI_J784S4_CSI2TX(obj);

    memory_region_init_io(&s->iomem, obj, &csi2tx_ops, s,
                          TYPE_TI_J784S4_CSI2TX, TI_CSI2TX_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int i = 0; i < TI_CSI2TX_NUM_IRQS; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[i]);
    }
    s->cb_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, csi2tx_cb_tick, s);
    s->ulps_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, csi2tx_ulps_tick, s);
}

static const VMStateDescription vmstate_csi2tx = {
    .name = TYPE_TI_J784S4_CSI2TX,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIJ784S4Csi2TxState, TI_CSI2TX_REG_WORDS),
        VMSTATE_BOOL(cfg_active, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(cfg_pending, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(frame_active, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(cb_armed, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps_exiting, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps_clk_awake, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps_dl_awake, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps_clk_done, TIJ784S4Csi2TxState),
        VMSTATE_BOOL(ulps_dl_done, TIJ784S4Csi2TxState),
        VMSTATE_INT64(ulps_clk_due, TIJ784S4Csi2TxState),
        VMSTATE_INT64(ulps_dl_due, TIJ784S4Csi2TxState),
        VMSTATE_UINT32(frames, TIJ784S4Csi2TxState),
        VMSTATE_TIMER_PTR(cb_timer, TIJ784S4Csi2TxState),
        VMSTATE_TIMER_PTR(ulps_timer, TIJ784S4Csi2TxState),
        VMSTATE_END_OF_LIST()
    }
};

static void csi2tx_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, csi2tx_reset);
    dc->vmsd = &vmstate_csi2tx;
    dc->desc = "TI J784S4 CSI_TX_IF (shim, Cadence CSI2TX v2, INTD)";
}

static const TypeInfo csi2tx_types[] = {
    {
        .name = TYPE_TI_J784S4_CSI2TX,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4Csi2TxState),
        .instance_init = csi2tx_init,
        .class_init = csi2tx_class_init,
    },
};

DEFINE_TYPES(csi2tx_types)
