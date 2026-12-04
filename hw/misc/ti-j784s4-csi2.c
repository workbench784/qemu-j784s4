/*
 * TI J784S4 camera inputs: CSI_RX_IF and DPHY_RX register models.
 *
 * CSI_RX_IF (one 64 KiB window per instance, TRM SPRUJ52E 12.7.1):
 *   0x0000 the TI shim (csi_rx_if: ID, VP0/1, CNTL, 32 DMA contexts),
 *   0x4000 the Cadence CSI2RX controller (csirx),
 *   0x8000 the INTD (intd_cfg).
 * DPHY_RX (TRM 12.7.2): the Cadence D-PHY RX, 0x1100 bytes.
 *
 * Registers, reset values and access types are generated from TI's
 * register workbook (sheets 74 CSI_RX_IF0 and 98 DPHY_RX0)
 * into ti-j784s4-csi2-regs.c.inc by scripts/ti-csi2-gen-regs.py.  The
 * behaviour on top of the sheets (stream start/stop, D-PHY lane state,
 * lane ready, interrupts) is what TI's Linux 11.02.18 drivers
 * (cdns-csi2rx.c, j721e-csi2rx.c, cdns-dphy-rx.c) poll for; where the TRM
 * does not say how the hardware gets there, the model's choice is named
 * in docs/j784s4/blocks/camera/model.md.  Frames come from the model's own
 * source
 * (csi2rx_frame_tick(): no D-PHY timing; packet faults only from the
 * error-inject property, csi2rx_frame_errors()).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-j784s4-csi2.h"
#include "hw/misc/ti-j784s4-bcdma-csi.h"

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

#include "ti-j784s4-csi2-regs.c.inc"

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

static void csi_reset_regs(uint32_t *regs, const TIJ784S4CsiReg *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        for (uint32_t j = 0; j < t[i].cnt; j++) {
            regs[(t[i].off + j * t[i].stride) / 4] = t[i].reset;
        }
    }
}

static uint32_t csi_apply(const TIJ784S4CsiReg *r, uint32_t old, uint32_t v)
{
    uint32_t nv = (old & ~r->wmask) | (v & r->wmask);

    nv &= ~(v & r->w1c);
    nv |= v & r->w1s;
    return nv;
}

/* ---- CSI_RX_IF ---- */

/* csirx offsets (sheet 075 lines 219-1331; TI's Linux cdns-csi2rx.c:25-79) */
#define CSIRX_SOFT_RESET            0x4004
#define CSIRX_STATIC_CFG            0x4008
#define   STATIC_LANE_NB(v)         (((v) >> 8) & 7)
#define   STATIC_DL_MAP(v, l)       (((v) >> (16 + 4 * (l))) & 7)
#define CSIRX_MONITOR_IRQS          0x4018
#define CSIRX_MONITOR_IRQS_MASK     0x401c
#define CSIRX_INFO_IRQS             0x4020
#define CSIRX_INFO_IRQS_MASK        0x4024
#define CSIRX_ERROR_IRQS            0x4028
#define CSIRX_ERROR_IRQS_MASK       0x402c
#define CSIRX_DPHY_LANE_CONTROL     0x4040
#define CSIRX_DPHY_STATUS           0x4048
#define CSIRX_STREAM_CTRL(n)        (0x4100 + (n) * 0x100)
#define CSIRX_STREAM_STATUS(n)      (0x4104 + (n) * 0x100)
#define   STREAM_CTRL_START         BIT(0)
#define   STREAM_CTRL_STOP          BIT(1)
#define   STREAM_CTRL_ABORT         BIT(2)
#define   STREAM_CTRL_SOFT_RST      BIT(4)
#define   STREAM_STATUS_RUNNING     BIT(31)
#define CSIRX_STREAM_DATA_CFG(n)    (0x4108 + (n) * 0x100)
#define   DATA_CFG_VC_SELECT(v)     ((v) >> 16)
#define   DATA_CFG_ENABLE_DT1       BIT(15)
#define   DATA_CFG_DT1(v)           (((v) >> 8) & 0x3f)
#define   DATA_CFG_ENABLE_DT0       BIT(7)
#define   DATA_CFG_DT0(v)           ((v) & 0x3f)
#define CSIRX_STREAM_TIMER(n)       (0x411c + (n) * 0x100)
#define   STREAM_TIMER_COUNT        0x01ffffff
#define SHIM_CNTL                   0x0010
#define   SHIM_CNTL_STREAM_IDLE(n)  BIT(8 + (n))
#define   SHIM_CNTL_PIXEL_RESET     BIT(0)  /* 0: in reset, 1: running */
#define INTD_ENABLE_LEVEL           0x8100
#define INTD_ENABLE_PULSE           0x8104
#define INTD_ENABLE_CLR_LEVEL       0x8300
#define INTD_ENABLE_CLR_PULSE       0x8304
#define INTD_STATUS_LEVEL           0x8500
#define INTD_STATUS_PULSE           0x8504
#define INTD_STATUS_CLR_LEVEL       0x8700
#define INTD_STATUS_CLR_PULSE       0x8704
#define INTD_VECTOR_LEVEL           0x8a80
#define INTD_VECTOR_PULSE           0x8a84
#define INTD_INTR_VECTOR            0x8014
/* error handling (sheet 075 lines 293, 513, 523, 547; TRM 12.7.1.3.8.6-7) */
#define CSIRX_ERROR_BYPASS_CFG      0x4010
#define   BYPASS_CRC                BIT(0)
#define   BYPASS_ECC                BIT(1)
#define   BYPASS_DATA_ID            BIT(2)
#define CSIRX_DPHY_ERR_STATUS_IRQ   0x404c
#define CSIRX_DPHY_ERR_IRQ_MASK     0x4050
#define   DPHY_ERR_SOTHS(l)         BIT(8 + 4 * (l))
#define CSIRX_ERROR_DEBUG           0x4074
#define   ERROR_PAYLOAD_CRC         BIT(4)
#define   ERROR_HEADER_ECC          BIT(5)
#define   ERROR_DATA_ID             BIT(7)
#define   ERROR_FRONT_FIFO_OVF      BIT(0)
#define   ERROR_CORRECTED_ECC       BIT(6)
#define   ERROR_SP_INVALID          BIT(9)
#define   ERROR_LP_NO_PAYLOAD       BIT(10)
#define   ERROR_TRUNCATED_PACKET    BIT(11)
#define   ERROR_TRUNC_HDR           BIT(12)
#define   ERROR_STREAM_FIFO_OVF(n)  BIT(16 + (n))
/* INFO_IRQS events with no stream behind them (sheet 075 INFO_IRQS) */
#define   INFO_SLEEP                BIT(2)
#define   INFO_WAKEUP               BIT(3)
#define   INFO_ECC_SPARES_NONZERO   BIT(4)
#define   INFO_DESKEW_ENTRY         BIT(5)
#define   INFO_SP_GENERIC_RCVD      BIT(6)
#define CSIRX_STREAMS               4
#define CSIRX_CORE_BASE             0x4000
#define CSIRX_CORE_END              0x5000
#define CSIRX_INTEGRATION_DEBUG     0x4060
#define   INFO_SP_RCVD              BIT(0)
#define   INFO_LP_RCVD              BIT(1)
#define   INFO_STREAM_STOP(n)       BIT(7 + 2 * (n))
#define   INFO_STREAM_ABORT(n)      BIT(8 + 2 * (n))
#define   ERROR_INVALID_ACCESS      BIT(8)
/* Packet errors (sheet 075 ERROR_IRQS bits 4-7; TRM 12.7.1.3.8.6-8) */
#define   ERROR_HEADER_CORR_ECC     BIT(6)
#define   ERROR_PACKET_ALL          (ERROR_PAYLOAD_CRC | ERROR_HEADER_ECC | \
                                     ERROR_HEADER_CORR_ECC | ERROR_DATA_ID)
/* INTD level/pulse source 0 (sheet 075 STATUS_LEVEL_FIFO_OVERFLOW) */
#define   INTD_FIFO_OVERFLOW        BIT(0)
/* per stream, sheet 075 lines 672-743 (stream 0) */
#define CSIRX_STREAM_MON_CTRL(n)    (0x4110 + (n) * 0x100)
#define   MON_FRAME_LENGTH(v)       ((v) >> 16)
#define   MON_FRAME_MON_EN          BIT(15)
#define   MON_FRAME_MON_VC(v)       (((v) >> 11) & 0xf)
#define   MON_TIMER_EOF             BIT(10)
#define   MON_TIMER_EN              BIT(9)
#define   MON_TIMER_VC(v)           (((v) >> 5) & 0xf)
#define   MON_LB_EN                 BIT(4)
#define   MON_LB_VC(v)              ((v) & 0xf)
#define CSIRX_STREAM_MON_FRAME(n)   (0x4114 + (n) * 0x100)
#define CSIRX_STREAM_MON_LB(n)      (0x4118 + (n) * 0x100)
#define CSIRX_STREAM_FCC_CFG(n)     (0x4120 + (n) * 0x100)
#define CSIRX_STREAM_FCC_CTRL(n)    (0x4124 + (n) * 0x100)
#define   FCC_EN                    BIT(0)
#define   FCC_VC(v)                 (((v) >> 1) & 0xf)
#define CSIRX_STREAM_FIFO_FILL(n)   (0x4128 + (n) * 0x100)
/* MONITOR_IRQS: 8 bits per stream (sheet 075 lines 312-344) */
#define   MONIRQ_TIMER              BIT(0)
#define   MONIRQ_LB                 BIT(1)
#define   MONIRQ_FCC_START          BIT(3)
#define   MONIRQ_FCC_STOP           BIT(4)
#define   MONIRQ_LINE_CNT_ERROR     BIT(7)
/*
 * TRM 5.5.5.1: the integration supports no line count error, frame
 * mismatch, frame count error, FCC start/stop, line/byte or timer
 * interrupt (nor the timer) on streams 1-3; only stream 0 has them.
 */
#define   MONIRQ_STREAM0_ONLY       (MONIRQ_TIMER | MONIRQ_LB | \
                                     MONIRQ_FCC_START | MONIRQ_FCC_STOP | \
                                     BIT(5) | BIT(6) | MONIRQ_LINE_CNT_ERROR)
/* ASF (sheet 075 lines 1341-1380) */
#define CSIRX_ASF_INT_STATUS        0x4900
#define CSIRX_ASF_INT_RAW_STATUS    0x4904
#define CSIRX_ASF_INT_MASK          0x4908
#define CSIRX_ASF_INT_TEST          0x490c
#define CSIRX_ASF_FATAL_SELECT      0x4910
#define   ASF_INT_ALL               0x7f
/* shim video ports (sheet 075 lines 126, 138) */
#define SHIM_VP0                    0x0008
#define SHIM_VP1                    0x000c
#define   SHIM_VP_EN_CFG            BIT(31)

#define R(off) (s->regs[(off) / 4])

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

static bool dphy_lane_ulps(TIJ784S4DphyRxState *p, int b);

/*
 * DPHY_STATUS (sheet 075): the PPI lane state of each lane.  A lane
 * enabled (bit b, clock bit 4) and out of reset (bit 12 + b, clock bit 16;
 * Linux sets both to run) sits in LP-11 stop state, not in ULPS (the
 * model's reading of TRM 12.7.1.3.8.3: the sensor never drives HS between
 * packets), unless the PHY reports it in ULPS (TRM 12.7.2.1.1: escape-mode
 * ULPS entry and exit on each data lane, the clock lane's ULPS;
 * dphy_lane_ulps()).
 */
static uint32_t csi2rx_dphy_status(TIJ784S4Csi2RxState *s)
{
    uint32_t dphy = 0, lanes = R(CSIRX_DPHY_LANE_CONTROL);

    /* HW-VERIFY(csi): with no sensor driving the link, every lane that is enabled and out of reset in the CSI2RX DPHY_LANE_CONTROL reads StopState = 1 and ULPSActiveNot = 1 in DPHY_STATUS (all four data lanes and the clock lane: 00333307h), whether or not the DPHY_RX has been started; TI: TRM 12.7.1.3.8.3 and workbook sheet 74 DPHY_STATUS say what the bits mean, not what an input with no sensor (or an unpowered one) reports; check: on an EVM with nothing in the CSI connector and CSI_RX_IF0 powered (Linux j721e-csi2rx probed and kept active), `devmem2 0x04504040 w 0x1F01F` (lanes enabled and out of reset, as cdns-csi2rx.c writes them), then `devmem2 0x04504048 w`: 0x00333307 means the model is right; 0 or other lane bits mean an open input does not look like LP-11 */
    if ((lanes & BIT(4)) && (lanes & BIT(16))) {
        /* in ULPS: StopState 0, ULPSActiveNot 0, RxULPSClkNot 0 */
        if (!(s->dphy && dphy_lane_ulps(s->dphy, 4))) {
            dphy |= BIT(0) | BIT(1) | BIT(2);
        }
    }
    for (int i = 0; i < 4; i++) {
        if ((lanes & BIT(i)) && (lanes & BIT(12 + i))) {
            /* in ULPS: StopState 0, ULPSActiveNot 0, RxULPSEsc 1 */
            if (s->dphy && dphy_lane_ulps(s->dphy, i)) {
                dphy |= BIT(2) << (8 + 4 * i);
            } else {
                dphy |= (BIT(0) | BIT(1)) << (8 + 4 * i);
            }
        }
    }
    return dphy;
}

static void csi2rx_update(TIJ784S4Csi2RxState *s)
{
    uint32_t err = R(CSIRX_ERROR_IRQS) & R(CSIRX_ERROR_IRQS_MASK);
    uint32_t info = R(CSIRX_INFO_IRQS) & R(CSIRX_INFO_IRQS_MASK);
    uint32_t mon = R(CSIRX_MONITOR_IRQS) & R(CSIRX_MONITOR_IRQS_MASK);
    uint32_t lvl = R(INTD_STATUS_LEVEL) & R(INTD_ENABLE_LEVEL);
    uint32_t pls = R(INTD_STATUS_PULSE) & R(INTD_ENABLE_PULSE);
    /*
     * ASF (sheet 075 ASF_INT_STATUS: raw and unmasked; TRM Table 12-465:
     * any ASF_INT_STATUS bit asserts CSI_FATAL or CSI_NONFATAL as
     * ASF_FATAL_NONFATAL_SELECT picks).
     */
    uint32_t asf = R(CSIRX_ASF_INT_RAW_STATUS) & ~R(CSIRX_ASF_INT_MASK) &
                   ASF_INT_ALL;
    uint32_t fatal_sel = R(CSIRX_ASF_FATAL_SELECT);
    uint32_t dphy_err = R(CSIRX_DPHY_ERR_STATUS_IRQ) &
                        R(CSIRX_DPHY_ERR_IRQ_MASK);

    /* The INTD's masked vectors (sheet 075 lines 1511, 1513). */
    R(INTD_VECTOR_LEVEL) = lvl;
    R(INTD_VECTOR_PULSE) = pls;
    /* HW-VERIFY(csi): the CSI_RX_IF INTD_CFG_INTR_VECTOR_REG reads the input number (0-4, the bit of the level/pulse ENABLE and STATUS registers) of the lowest STATUS & ENABLE bit over the level and pulse sets, 0 when none (as the DMPAC and CPSW INTD models read theirs); TI: sheet 74 gives only "Interrupt Vector Register", R, reset 0; check: with CSI_RX_IF0 powered write 4 to 0x04508100 (level enable VP0_ERROVERFLOW) and 4 to 0x04508500 (level status set), then read 0x04508014: 2 means the model is right; clear with 4 to 0x04508700 */
    R(INTD_INTR_VECTOR) = (lvl | pls) ? ctz32(lvl | pls) : 0;

    R(CSIRX_DPHY_STATUS) = csi2rx_dphy_status(s);

    /* Shim CNTL STREAMn_IDLE follows the controller's stream state. */
    for (int n = 0; n < CSIRX_STREAMS; n++) {
        if (R(CSIRX_STREAM_STATUS(n)) & STREAM_STATUS_RUNNING) {
            R(SHIM_CNTL) &= ~SHIM_CNTL_STREAM_IDLE(n);
        } else {
            R(SHIM_CNTL) |= SHIM_CNTL_STREAM_IDLE(n);
        }
    }

    /* TRM 12.7.1.3.4, Table 12-465. */
    /* HW-VERIFY(csi): DPHY_ERR_STATUS_IRQ & DPHY_ERR_IRQ_MASK_CFG (a mask bit 1 enables, as ERROR_IRQS_MASK_CFG) drives CSI_RX_IFn_CSI_ERR_IRQ with the ERROR_IRQS; TI: sheet 74 names the fields "mask" without a polarity and Table 12-465 lists no line for them; check: on an EVM streaming TI's OV5640 overlay on CSI_RX_IF2, read DPHY_ERR_STATUS_IRQ (0x0452404C); if a DLn bit is set, write 1 to that bit of 0x04524050 and read GICD_ISPENDR for the CSI_RX_IF2 CSI_ERR_IRQ line: pending means the model is right, then write 0 to 0x04524050 and clear the status bit */
    qemu_set_irq(s->irq[TI_CSI2RX_IRQ_ERR], (err | dphy_err) != 0);
    /* HW-VERIFY(csi): the CSI_RX_IF INTD's level and pulse interrupts (STATUS & ENABLE) drive CSI_RX_IFn_CSI_IRQ (GIC SPI_IN 184 + 4n) and the unmasked MONITOR_IRQS drive CSI_RX_IFn_CSI_LEVEL (SPI_IN 186 + 4n); TI: TRM 12.7.1.3.4 names two lines for each: Table 12-463 describes CSI_LEVEL_0 as "PSI_L fifo overflow or VP0/VP1 frame/line mismatch" (the INTD's level sources), while Table 12-465 lists the INTD level enable and status registers under CSI_RX_CSI_IRQ and MONITOR_IRQS_MASK_CFG under CSI_RX_CSI_LEVEL; the model follows Table 12-465 (the independent cases B12 and B29 accept either line); check: with CSI_RX_IF0 powered (Linux j721e-csi2rx probed) set bit 0 in the INTD level enable register at 0x04508100 and in the level status (set) register at 0x04508500, then read GICD_ISPENDR5 at 0x01800214: bit 24 (INTID 184, CSI_IRQ) means the model is right, bit 26 (INTID 186, CSI_LEVEL) means Table 12-463 is; clear the status at 0x04508700 afterwards */
    qemu_set_irq(s->irq[TI_CSI2RX_IRQ_CSI], (err | info | lvl | pls) != 0);
    qemu_set_irq(s->irq[TI_CSI2RX_IRQ_LEVEL], mon != 0);
    qemu_set_irq(s->irq[TI_CSI2RX_IRQ_FATAL], (asf & fatal_sel) != 0);
    qemu_set_irq(s->irq[TI_CSI2RX_IRQ_NONFATAL], (asf & ~fatal_sel) != 0);
}

/*
 * ERROR_IRQS INVALID_ACCESS_IRQ, "Invalid access to the configuration
 * register space" (sheet 075): the model's reading is an access to an
 * offset of the Cadence core's window (0x4000-0x4fff) that the sheet
 * gives no register for.  TI's Linux never makes one.
 */
static void csi2rx_invalid_access(TIJ784S4Csi2RxState *s, hwaddr off)
{
    if (off >= CSIRX_CORE_BASE && off < CSIRX_CORE_END) {
        R(CSIRX_ERROR_IRQS) |= ERROR_INVALID_ACCESS;
        csi2rx_update(s);
    }
}

static uint64_t csi2rx_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4Csi2RxState *s = opaque;
    const TIJ784S4CsiReg *r = csi_find(ti_csi2rx_regs,
                                       ARRAY_SIZE(ti_csi2rx_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of unknown offset 0x%"
                      HWADDR_PRIx "\n", __func__, off);
        csi2rx_invalid_access(s, off);
        return 0;
    }
    if (off == CSIRX_DPHY_STATUS) {
        /* the PHY's lane state may change between accesses (ULPS) */
        R(CSIRX_DPHY_STATUS) = csi2rx_dphy_status(s);
    }
    if (off == CSIRX_ASF_INT_STATUS) {
        /* masked status: the raw status where the mask bit is clear */
        return R(CSIRX_ASF_INT_RAW_STATUS) & ~R(CSIRX_ASF_INT_MASK) &
               ASF_INT_ALL;
    }
    return s->regs[intd_store(off) / 4] & ~r->wo;
}

/*
 * The frame source (the model's, not TI's:
 * docs/j784s4/blocks/camera/model.md).  While a
 * stream runs (STREAMn_STATUS RUNNING) and the link is up (the clock lane
 * and the physical lanes of the LANE_NB logical data lanes, mapped by
 * STATIC_CFG DLn_MAP, enabled and out of reset in DPHY_LANE_CONTROL, as
 * TI's Linux sets them, cdns-csi2rx.c:374-406), every 1/30 s of
 * virtual time a sensor sends one frame on each virtual channel of its
 * channels (property "source": a list of VC 0-15 and long-packet data
 * type pairs, default "0:1e", VC 0 YUV422 8-bit; csi2rx_set_source()).
 * A VC's frame, in the order the list first names the VC, is a Frame
 * Start short packet (DT 0x00, data field = frame number 1-0xffff, MIPI
 * CSI-2 9.8.1), CSI_SRC_LINES long packets of each of the VC's data
 * types (CSI_SRC_PIXELS pixels: the data type's bits per pixel give the
 * bytes of a line, csi_dt_bpp()) and a Frame End short packet (DT 0x01).
 * The
 * whole frame arrives at one instant: no line timing; only the monitor
 * timer counting from EOF (TIMER_EOF) puts the FE CSI_SRC_EOF_NS after
 * the FS.  Property inject-error (ERROR_IRQS bits 4-7, one shot) makes
 * the next frame's first line packet a bad one (csi2rx_stream_error()),
 * on the source's first channel.
 * The protocol
 * block (csi2rx_frame_rx()) flags the packets (INFO_IRQS SP_RCVD,
 * LP_RCVD), shows the last one in INTEGRATION_DEBUG, and runs each
 * stream's monitor (MONITOR_FRAME, the frame capture counter FCC, the
 * timer, line/byte and truncated-frame interrupts, the FIFO fill level;
 * TRM 12.7.1.3.8.9-12) on the VCs its STREAMn_DATA_CFG VC_SELECT takes
 * (0: all, else the VCs' bits).  A stream outputs a channel's lines when
 * VC_SELECT takes the channel's VC and its DATA_CFG data types take the
 * channel's DT (ENABLE_DT0/1 off or a DATATYPE_SELECT of that DT), the
 * FCC does not hold the stream back and no packet error stops it.  An
 * output channel feeds the DMA while
 * the shim's pixel interface is out of reset (CNTL PIXEL_RESET 1): each
 * enabled context (DMACNTX_j EN_CFG, Linux's SHIM_DMACNTX_EN) whose
 * VIRTCH_CFG and DATTYP_CFG are an output channel's (sheet 075 EN_CFG: a
 * context extracts only its VC and data type) sends the frame of
 * the test pattern on its PSI-L thread 0x4940 + 0x20 * n + j (TI
 * k3-psil-j784s4.c:130-225) to the BCDMA rchan paired with it
 * (ti_bcdma_csi_frame()), unpacked and re-formatted as its data type
 * and YUV422_MODE_CFG / PCK12_CFG say (csi2rx_fill()); a context whose frame the DMA does not take
 * overflows the PSI-L FIFO (csi2rx_frame_tick()).  Which of the four
 * streams feeds the shim is not looked at: any stream that outputs does.
 * Rate and size are the model's choices, the VCs and DTs property
 * source's (TRM 12.7.1.1.1: up to 16 VCs; 12.7.1.3.8.3: with the reset
 * configuration all VCs and DTs come out); property
 * test-pattern=off sends
 * nothing, as a link with no sensor.
 */
#define CSI_FRAME_NS            (NANOSECONDS_PER_SECOND / 30)
#define CSI_PSIL_THREAD(n, j)   (0x4940 + 0x20 * (n) + (j))
#define SHIM_DMACNTX(j)         (0x20 + 0x20 * (j))
#define SHIM_DMACNTX_EN         BIT(31)
#define CSI_SRC_DT_FS           0x00
#define CSI_SRC_DT_FE           0x01
#define CSI_SRC_DT_RESERVED     0x38    /* inject-error DATA_ID: reserved */
/*
 * FS to FE: the active 480 of 525 lines of a 640x480 frame period (VGA
 * timing, the model's choice); used only for TIMER_EOF.
 */
#define CSI_SRC_EOF_NS          (CSI_FRAME_NS * CSI_SRC_LINES / 525)
#define CSI_SRC_LINES           480
#define CSI_SRC_PIXELS          640
#define CSI_SRC_LINE_BYTES      1280    /* 640 pixels of YUV422 8-bit */
/*
 * FIFO peak fill level reported for a frame: one line in 32-bit FIFO
 * words (TRM 12.7.1.3.8.13: a 32-bit pixel interface).  The model's
 * choice: with no clocks modelled the FIFO never fills further.
 */
#define CSI_SRC_FIFO_PEAK       (CSI_SRC_LINE_BYTES / 4)
#define   SHIM_DMACNTX_VC(v)      (((v) >> 6) & 0xf)
#define   SHIM_DMACNTX_DT(v)      ((v) & 0x3f)
/*
 * CSI_RX_MAIN_CLK, the clock the stream monitor timers count (TRM
 * 12.7.1.3.3: the CSI2 core's clock, 500 MHz at most).
 */
/* HW-VERIFY(csi): the CSI2RX STREAMn_TIMER COUNT counts CSI_RX_MAIN_CLK cycles at 500 MHz (2 ns each), and the count restarts at every SOF/EOF of the timer's VC, so a COUNT longer than the frame period never fires; TI: sheet 74 STREAMn_TIMER gives COUNT in clock cycles, TRM 12.7.1.3.8.11 and 12.7.1.3.3 (500 MHz is the maximum; the rate on the EVM and what a new frame does to a running count are not said); check: with TI's OV5640 overlay streaming 30 frames/s on CSI_RX_IF2, set STREAM0_TIMER (0x0452411C) to 0x1000000 (33.6 ms at 500 MHz), then 0x800000, with MONITOR_CTRL (0x04524110) 0x8200, and count MONITOR_IRQS (0x04524018) bit 0 per second: 0 and 30 mean the model is right */
#define CSI_MAIN_CLK_HZ         500000000ULL

/* Frame capture counter state of a stream (TRM 12.7.1.3.8.10) */
enum {
    CSI_FCC_OUT,        /* FCC off or started: the stream outputs */
    CSI_FCC_WAIT,       /* FCC_EN with FRAME_COUNT_START: wait for it */
    CSI_FCC_DONE,       /* FRAME_COUNT_STOP reached: output stopped */
};

/*
 * The link is up when the clock lane and the physical lane of every
 * logical data lane 0 .. LANE_NB - 1 (STATIC_CFG DLn_MAP, 1-4 for the
 * physical lanes 0-3, cdns-csi2rx.c:374-396) are enabled and out of reset
 * in DPHY_LANE_CONTROL (bits 4, 16 and i, 12 + i; cdns-csi2rx.c:400-406).
 */
/* HW-VERIFY(csi): a STATIC_CFG LANE_NB of 0 or above 4, or a DLn_MAP of 0 or above 4 for a used logical lane, gives no link (no packets received), and so does a used lane that is not enabled and out of reset in DPHY_LANE_CONTROL; TI: sheet 74 STATIC_CFG gives the fields (lane count, logical-to-physical lane map) and that it is set before the streams start, not what an invalid value does; check: on an EVM streaming TI's OV5640 overlay (2 lanes) on CSI_RX_IF2, stop, write STATIC_CFG (0x04524008) with LANE_NB 3 and the lanes of 0x04524040 unchanged, start, and read INFO_IRQS (0x04524020) bits 0-1 after 100 ms: 0 means the model is right */
static bool dphy_ready(TIJ784S4DphyRxState *s);

/*
 * The PPI (TRM 12.7.2.1.3.1, Figure 12-535): CSI_RX_IFn receives over the
 * PPI from DPHY_RXn, which also gives it its byte clock (RXBYTECLKHS,
 * CSI_RX_BYTE_CLK, Table 12-468).  With the PHY not started (or held in
 * reset or powered off) no byte clock and no packets reach the
 * controller: the model's frame source sends nothing.
 */
/* HW-VERIFY(csi): a CSI_RX_IFn stream receives no packets (no INFO_IRQS SP/LP_RCVD, no frames to the DMA) while its DPHY_RXn is not ready (CMN0_CMN_DIG_TBIT2 bits 0 and 10, wrapper LANE_RSTB_CMN set, PSO_CMN clear), and receives again once it is; TI: TRM 12.7.2.1.3.1 and Figure 12-535 give the PPI link and RXBYTECLKHS as the CSI_RX_IF's byte clock, Table 12-468 CSI_RX_BYTE_CLK, not what the controller shows without the byte clock; check: on an EVM streaming TI's OV5640 overlay on CSI_RX_IF2, clear bit 23 of 0x045A1000 (DPHY_RX2 LANE_RSTB_CMN) and read INFO_IRQS (0x04524020) bits 0-1 after clearing them and waiting 100 ms: 0 means the model is right; set bit 23 again and they come back */
static bool csi2rx_ppi_up(TIJ784S4Csi2RxState *s)
{
    return !s->dphy || dphy_ready(s->dphy);
}

static bool csi2rx_link_up(TIJ784S4Csi2RxState *s)
{
    uint32_t cfg = R(CSIRX_STATIC_CFG);
    uint32_t nb = STATIC_LANE_NB(cfg);
    uint32_t need = BIT(4) | BIT(16);

    if (nb < 1 || nb > 4) {
        return false;
    }
    for (uint32_t l = 0; l < nb; l++) {
        uint32_t p = STATIC_DL_MAP(cfg, l);

        if (p < 1 || p > 4) {
            return false;
        }
        need |= BIT(p - 1) | BIT(12 + p - 1);
    }
    if ((R(CSIRX_DPHY_LANE_CONTROL) & need) != need || !csi2rx_ppi_up(s)) {
        return false;
    }
    /*
     * A lane in ULPS carries no HS traffic (TRM 12.7.2.1.1: each data lane
     * runs HS or ULP on its own): the link needs the clock lane and every
     * used data lane out of ULPS; unused lanes may sit in ULPS.
     */
    for (int b = 0; b < 5; b++) {
        if ((need & BIT(b)) && s->dphy && dphy_lane_ulps(s->dphy, b)) {
            return false;
        }
    }
    return true;
}

/*
 * Bits per pixel of a long-packet data type the source can send, 0 for
 * one it cannot (MIPI CSI-2 v1.3 data types; TRM 12.7.1.1.1 "YUV420,
 * YUV422, RGB, Raw, and User Defined", 12.7.1.3.5 Figures 12-517 to
 * 12-523; RAW16/RAW20 are CSI-2 v2.0, TRM 12.7.1.1.1 "partial MIPI CSI
 * v2.0").  YUV420 8/10-bit (18h, 19h, 1Ch, 1Dh) have lines of two sizes
 * and are left out; 1Ah, legacy YUV420 8-bit, has 12 bits a pixel on
 * every line.
 */
static int csi_dt_bpp(uint32_t dt)
{
    switch (dt) {
    case 0x12:                  /* embedded 8-bit non-image data */
    case 0x2a:                  /* RAW8 */
        return 8;
    case 0x1a:                  /* legacy YUV420 8-bit */
    case 0x2c:                  /* RAW12 */
        return 12;
    case 0x1e:                  /* YUV422 8-bit */
    case 0x20:                  /* RGB444 */
    case 0x21:                  /* RGB555 */
    case 0x22:                  /* RGB565 */
    case 0x2e:                  /* RAW16 */
        return 16;
    case 0x1f:                  /* YUV422 10-bit */
    case 0x2f:                  /* RAW20 */
        return 20;
    case 0x23:                  /* RGB666 */
        return 18;
    case 0x24:                  /* RGB888 */
        return 24;
    case 0x28:                  /* RAW6 */
        return 6;
    case 0x29:                  /* RAW7 */
        return 7;
    case 0x2b:                  /* RAW10 */
        return 10;
    case 0x2d:                  /* RAW14 */
        return 14;
    default:
        /* 30h-37h: user defined 8-bit */
        return dt >= 0x30 && dt <= 0x37 ? 8 : 0;
    }
}

/* The VCs of the source's channels, one bit each */
static uint32_t csi2rx_src_vcs(TIJ784S4Csi2RxState *s)
{
    uint32_t vcs = 0;

    for (uint32_t i = 0; i < s->src_n; i++) {
        vcs |= BIT(s->src_vc[i]);
    }
    return vcs;
}

/* The source's first channel on @vc, -1 for none */
static int csi2rx_src_on_vc(TIJ784S4Csi2RxState *s, uint32_t vc)
{
    for (uint32_t i = 0; i < s->src_n; i++) {
        if (s->src_vc[i] == vc) {
            return i;
        }
    }
    return -1;
}

/*
 * Stream @n processes @vc: DATA_CFG VC_SELECT 0 (every virtual channel
 * taken) or its bit 16 + VC set (sheet 075 STREAMn_DATA_CFG; TRM
 * 12.7.1.3.8.9: FCC_VC has to agree with the virtual channels the stream
 * can see).
 */
static bool csi2rx_vc_sel(TIJ784S4Csi2RxState *s, int n, uint32_t vc)
{
    uint32_t sel = DATA_CFG_VC_SELECT(R(CSIRX_STREAM_DATA_CFG(n)));

    return !sel || (sel & BIT(vc));
}

/*
 * The source's VCs stream @n processes.  A stream sees nothing of a VC it
 * does not process: no monitor, no FCC, no output.
 */
static uint32_t csi2rx_stream_vcs(TIJ784S4Csi2RxState *s, int n)
{
    uint32_t vcs = 0;

    for (uint32_t i = 0; i < s->src_n; i++) {
        if (csi2rx_vc_sel(s, n, s->src_vc[i])) {
            vcs |= BIT(s->src_vc[i]);
        }
    }
    return vcs;
}

/*
 * Stream @n's input selection (sheet 075 STREAMn_DATA_CFG): VC_SELECT 0
 * takes every virtual channel, else only those whose bit 16 + VC is set;
 * with ENABLE_DT0 or ENABLE_DT1 set only the data types selected there
 * are processed (TRM 12.7.1.3.8.13 step 4).  True if the stream takes
 * the lines of the source's channel @i.
 */
/* HW-VERIFY(csi): a stream whose STREAMn_DATA_CFG takes the source's VC but not its line data type outputs nothing to the shim, while its monitor (STREAMn_MONITOR_CTRL, with VC fields of its own) still sees the frame (a stream not taking the VC sees nothing, csi2rx_stream_vcs()); TI: sheet 74 STREAMn_DATA_CFG (the VCs and data types the stream processes and outputs), silent on the monitor; check: with TI's OV5640 overlay streaming YUV422 (DT 1Eh) on CSI_RX_IF2, set STREAM0_DATA_CFG (0x04524108) to 0x000100AA (VC 0, DT0 RAW8 2Ah enabled) before START: no frames reach the DMA while STREAM0_MONITOR_FRAME (0x04524114) still counts means the model is right */
/* HW-VERIFY(csi): a stream with neither ENABLE_DT0 nor ENABLE_DT1 set in STREAMn_DATA_CFG outputs every data type, one with either set only the enabled data types; TI: sheet 74 STREAMn_DATA_CFG gives ENABLE_DTn "Enable processing of dtn" and says nothing of a stream with no DT enabled (VC_SELECT 0 is "all Virtual Channels"); upstream Linux cdns-csi2rx.c before multistream wrote only VC_SELECT and captured; check: with TI's OV5640 overlay on CSI_RX_IF2 streaming UYVY (DT 1Eh), set STREAM0_DATA_CFG (0x04524108) to 0, then to 0x9E (DT0 1Eh enabled), then to 0xAA (DT0 2Ah, RAW8): frames in the first two cases and none in the third means the model is right */
static bool csi2rx_stream_takes(TIJ784S4Csi2RxState *s, int n, uint32_t i)
{
    uint32_t dc = R(CSIRX_STREAM_DATA_CFG(n));
    uint32_t dt = s->src_dt[i];

    if (!csi2rx_vc_sel(s, n, s->src_vc[i])) {
        return false;
    }
    if (!(dc & (DATA_CFG_ENABLE_DT0 | DATA_CFG_ENABLE_DT1))) {
        return true;
    }
    return ((dc & DATA_CFG_ENABLE_DT0) && DATA_CFG_DT0(dc) == dt) ||
           ((dc & DATA_CFG_ENABLE_DT1) && DATA_CFG_DT1(dc) == dt);
}

/*
 * The source's channel in @chans whose lines the shim's DMA context @j
 * takes (sheet 075 DMACNTX_j: an enabled context extracts its VC and DT),
 * -1 for none.
 */
static int csi2rx_cntx_takes(TIJ784S4Csi2RxState *s, int j, uint32_t chans)
{
    uint32_t c = R(SHIM_DMACNTX(j));

    if (!(c & SHIM_DMACNTX_EN)) {
        return -1;
    }
    for (uint32_t i = 0; i < s->src_n; i++) {
        if ((chans & BIT(i)) && SHIM_DMACNTX_VC(c) == s->src_vc[i] &&
            SHIM_DMACNTX_DT(c) == s->src_dt[i]) {
            return i;
        }
    }
    return -1;
}

/*
 * The stream monitor is on for a VC in @vcs: FRAME_MON_EN and
 * FRAME_MON_VC (TRM 12.7.1.3.8.10-12 set both for the frame counter, the
 * timer and the line/byte counter; "all the Virtual Channel fields ...
 * set to the correct VC": a wrong one gives no event).
 */
static bool csi2rx_mon_on(uint32_t mon, uint32_t vcs)
{
    return (mon & MON_FRAME_MON_EN) && (vcs & BIT(MON_FRAME_MON_VC(mon)));
}

/*
 * The property "source" (the model's sensor, not TI's): a comma-separated
 * list of up to TI_CSI2RX_SRC_MAX channels "vc:dt", VC 0-15 in decimal
 * and a long-packet data type csi_dt_bpp() knows in hex, no pair twice.
 * Settable at run time (qom-set); the next frame uses it.
 */
static void csi2rx_set_source(Object *obj, const char *str, Error **errp)
{
    TIJ784S4Csi2RxState *s = TI_J784S4_CSI2RX(obj);
    g_auto(GStrv) parts = g_strsplit(str, ",", -1);
    uint8_t vc[TI_CSI2RX_SRC_MAX], dt[TI_CSI2RX_SRC_MAX];
    uint32_t k = 0;

    for (int i = 0; parts[i]; i++) {
        const char *p = g_strstrip(parts[i]), *end;
        unsigned long v, d;

        if (k == TI_CSI2RX_SRC_MAX) {
            error_setg(errp, "source: at most %d channels",
                       TI_CSI2RX_SRC_MAX);
            return;
        }
        if (qemu_strtoul(p, &end, 10, &v) || *end != ':' || v > 15 ||
            qemu_strtoul(end + 1, NULL, 16, &d) || !csi_dt_bpp(d)) {
            error_setg(errp, "source: '%s' is not vc:dt (VC 0-15, a "
                       "long-packet data type in hex)", p);
            return;
        }
        for (uint32_t m = 0; m < k; m++) {
            if (vc[m] == v && dt[m] == d) {
                error_setg(errp, "source: '%s' given twice", p);
                return;
            }
        }
        vc[k] = v;
        dt[k] = d;
        k++;
    }
    if (!k) {
        error_setg(errp, "source: no channel");
        return;
    }
    for (uint32_t i = 0; i < k; i++) {
        s->src_vc[i] = vc[i];
        s->src_dt[i] = dt[i];
        s->src_bytes[i] = CSI_SRC_PIXELS * csi_dt_bpp(dt[i]) / 8;
    }
    s->src_n = k;
    g_free(s->source);
    s->source = g_strdup(str);
}

static char *csi2rx_get_source(Object *obj, Error **errp)
{
    return g_strdup(TI_J784S4_CSI2RX(obj)->source);
}

/*
 * The stream monitor timers (TRM 12.7.1.3.8.11): COUNT cycles of
 * CSI_RX_MAIN_CLK after the frame's SOF (TIMER_EOF 0) or EOF (1, the FE
 * CSI_SRC_EOF_NS after the FS in the model's frame).  A new frame
 * restarts the count; COUNT 0 from the SOF fires at the frame.
 * mon_deadline[n] is the virtual time of stream n's pending timer
 * interrupt, -1 for none.
 */
static void csi2rx_mon_timer_arm(TIJ784S4Csi2RxState *s)
{
    int64_t next = -1;

    for (int n = 0; n < CSIRX_STREAMS; n++) {
        if (s->mon_deadline[n] >= 0 &&
            (next < 0 || s->mon_deadline[n] < next)) {
            next = s->mon_deadline[n];
        }
    }
    if (next < 0) {
        timer_del(s->mon_timer);
    } else {
        timer_mod(s->mon_timer, next);
    }
}

static void csi2rx_mon_timer_tick(void *opaque)
{
    TIJ784S4Csi2RxState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int n = 0; n < CSIRX_STREAMS; n++) {
        uint32_t mon = R(CSIRX_STREAM_MON_CTRL(n));

        if (s->mon_deadline[n] < 0 || s->mon_deadline[n] > now) {
            continue;
        }
        s->mon_deadline[n] = -1;
        /* STREAMn_TIMER_IRQ only if the monitor and its timer are still on */
        if (csi2rx_mon_on(mon, csi2rx_src_vcs(s)) && (mon & MON_TIMER_EN) &&
            (csi2rx_src_vcs(s) & BIT(MON_TIMER_VC(mon)))) {
            R(CSIRX_MONITOR_IRQS) |= MONIRQ_TIMER << (8 * n);
        }
    }
    csi2rx_mon_timer_arm(s);
    csi2rx_update(s);
}

static bool csi2rx_any_running(TIJ784S4Csi2RxState *s)
{
    for (int n = 0; n < 4; n++) {
        if (R(CSIRX_STREAM_STATUS(n)) & STREAM_STATUS_RUNNING) {
            return true;
        }
    }
    return false;
}

static void csi2rx_frame_arm(TIJ784S4Csi2RxState *s)
{
    if (s->test_pattern && csi2rx_any_running(s) &&
        !timer_pending(s->frame_timer)) {
        timer_mod(s->frame_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + CSI_FRAME_NS);
    }
}

/*
 * FCC_CTRL FCC_EN set: the stream waits for FRAME_COUNT_START, or with 0
 * ("the current frame") outputs at once; cleared: free running.
 */
static void csi2rx_fcc_enable(TIJ784S4Csi2RxState *s, int n, bool en)
{
    s->fcc[n] = (en && (R(CSIRX_STREAM_FCC_CFG(n)) & 0xffff)) ?
                CSI_FCC_WAIT : CSI_FCC_OUT;
}

/*
 * Stream @n's monitor for the frame @fn just received; true if the
 * stream outputs it.  Sheet 075 STREAMn_MONITOR_CTRL, _MONITOR_FRAME,
 * _MONITOR_LB, _TIMER, _FCC_CFG, _FCC_CTRL, _FIFO_FILL_LVL; TRM
 * 12.7.1.3.8.9-12.  The frame counter, MONITOR_FRAME, the timer and the
 * line/byte counter need the monitor on for the VC (csi2rx_mon_on();
 * 12.7.1.3.8.10: to read the frame count "software will first need to
 * enable the monitor control register").  The timer interrupt fires
 * STREAMn_TIMER COUNT cycles after the SOF, or after the EOF with
 * TIMER_EOF (CSI_SRC_EOF_NS later), at once with COUNT 0 from the SOF
 * (12.7.1.3.8.11, Figure 12-532; csi2rx_mon_timer_arm()).  A FRAME_LENGTH
 * longer than the frame's lines raises LINE_CNT_ERROR (TI does not say
 * which bit flags a truncated frame).  FCC: the output starts at the
 * frame FRAME_COUNT_START and stops at FRAME_COUNT_STOP, which ends the
 * stream (Figure 12-531: "PIXEL OUT STOP", "STREAM_STATUS IDLE"); the stop
 * frame is not output unless it is the start frame too.  Streams 1-3
 * have no timer and raise none of the MONIRQ_STREAM0_ONLY interrupts
 * (TRM 5.5.5.1).
 */
/* HW-VERIFY(csi): FCC_CFG STOP = M is the first frame not output (frames START..M-1 pass) except when STOP = START, where that one frame passes; TI: TRM 12.7.1.3.8.10 gives two examples, Stop = 1 / Start = 1 "will show a Frame of the Input" and Stop = F / Start = 1 "live image ... during 14 frames and then will freeze in the last one", and Figure 12-531 puts "PIXEL OUT STOP" at FRAME COUNT = M; the rule is the one that gives both counts; check: with TI's OV5640 overlay on CSI_RX_IF2 and the sensor started after the CSI_RX_IF (as 12.7.1.3.8.10 asks), set STREAM0_FCC_CFG (0x04524120) to 0x000F0001 and FCC_CTRL (0x04524124) to 1, queue 20 buffers and count the buffers the j721e-csi2rx driver completes: 14 means the model is right; repeat with 0x00010001: 1 */
/* HW-VERIFY(csi): on CSI_RX_IFn streams 1-3 the monitor's TIMER, LB, FCC_START, FCC_STOP, FRAME_CNT_ERROR, FRAME_MISMATCH and LINE_CNT_ERROR bits of MONITOR_IRQS never set and the stream timer does not run, while FCC frame capture itself (start/stop frames) still works; TI: TRM 5.5.5.1 lists these interrupts and "Timer" as unsupported by the integration for streams 1-3, sheet 74 still lists the STREAM1-3 bits and DEVICE_CONFIG STREAMn_MONITOR_PRESENT 1; check: on an EVM start STREAM1 on the sensor's VC with MONITOR_CTRL TIMER_EN (STREAM1_TIMER 0), LB_EN and FCC_CFG start/stop, read MONITOR_IRQS (0x04504018) bits 15:8 stay 0 while the same setup on stream 0 sets bits 0, 1, 3, 4 */
static bool csi2rx_stream_frame(TIJ784S4Csi2RxState *s, int n, uint32_t fn,
                                uint32_t vcs)
{
    uint32_t mon = R(CSIRX_STREAM_MON_CTRL(n));
    uint32_t fccc = R(CSIRX_STREAM_FCC_CTRL(n));
    uint32_t cfg = R(CSIRX_STREAM_FCC_CFG(n));
    uint32_t *fill = &R(CSIRX_STREAM_FIFO_FILL(n));
    bool mon_on = csi2rx_mon_on(mon, vcs);
    bool fcc_on = (fccc & FCC_EN) && (vcs & BIT(FCC_VC(fccc)));
    bool started = false;
    uint32_t irq = 0;
    bool out;

    if (mon_on) {
        R(CSIRX_STREAM_FCC_CTRL(n)) = (fccc & 0xffff) | (fn << 16);
    }
    if (fcc_on && s->fcc[n] == CSI_FCC_WAIT && fn == (cfg & 0xffff)) {
        irq |= MONIRQ_FCC_START;
        s->fcc[n] = CSI_FCC_OUT;
        started = true;
    }
    out = s->fcc[n] == CSI_FCC_OUT;
    if (mon_on) {
        uint32_t lb = R(CSIRX_STREAM_MON_LB(n));
        int lbc = csi2rx_src_on_vc(s, MON_LB_VC(mon));

        /* PACKET_SIZE: a line of the monitored VC's first channel */
        R(CSIRX_STREAM_MON_FRAME(n)) =
            (s->src_bytes[csi2rx_src_on_vc(s, MON_FRAME_MON_VC(mon))] << 16) |
            fn;
        if (MON_FRAME_LENGTH(mon) && CSI_SRC_LINES < MON_FRAME_LENGTH(mon)) {
            irq |= MONIRQ_LINE_CNT_ERROR;
        }
        if (n == 0 && (mon & MON_TIMER_EN) &&
            (vcs & BIT(MON_TIMER_VC(mon)))) {
            uint32_t count = R(CSIRX_STREAM_TIMER(n)) & STREAM_TIMER_COUNT;
            int64_t from = (mon & MON_TIMER_EOF) ? CSI_SRC_EOF_NS : 0;

            if (!count && !from) {
                /*
                 * 12.7.1.3.8.11: with COUNT 0 nothing is counted, yet the
                 * interrupt still fires at each EOF or SOF
                 */
                irq |= MONIRQ_TIMER;
                s->mon_deadline[n] = -1;
            } else {
                s->mon_deadline[n] =
                    qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + from +
                    muldiv64(count, NANOSECONDS_PER_SECOND, CSI_MAIN_CLK_HZ);
            }
            csi2rx_mon_timer_arm(s);
        }
        if ((mon & MON_LB_EN) && (vcs & BIT(MON_LB_VC(mon))) &&
            (lb >> 16) < CSI_SRC_LINES && (lb & 0xffff) < s->src_bytes[lbc]) {
            irq |= MONIRQ_LB;
        }
    }
    if (out && fcc_on && (cfg >> 16) && fn == (cfg >> 16)) {
        irq |= MONIRQ_FCC_STOP;
        s->fcc[n] = CSI_FCC_DONE;
        R(CSIRX_STREAM_STATUS(n)) &= ~STREAM_STATUS_RUNNING;
        out = started;
    }
    /* FIFO_FILL_LVL MODE 1: peak until stop; MODE 2: per frame */
    switch ((*fill >> 12) & 3) {
    case 1:
        *fill = (*fill & ~0x3ffu) | MAX(*fill & 0x3ff, CSI_SRC_FIFO_PEAK);
        break;
    case 2:
        *fill = (*fill & ~0x3ffu) | CSI_SRC_FIFO_PEAK;
        break;
    }
    if (n) {
        irq &= ~MONIRQ_STREAM0_ONLY;
    }
    R(CSIRX_MONITOR_IRQS) |= irq << (8 * n);
    return out;
}

/*
 * A packet error @err (ERROR_IRQS bits 4-7) in the frame stream @n is
 * taking; true if the stream still outputs the frame.  TRM 12.7.1.3.8.6:
 * with no bypass a reserved DT (DATA_ID), header ECC or payload CRC error
 * stops the frame and the stream; 12.7.1.3.8.7: with the bypass a CRC or
 * DATA_ID error lets the frame and the stream go on, a header ECC error
 * stops the frame and lets the stream go on to the next frame start
 * (8.8: the same); a corrected ECC error stops nothing.  The bypass bits
 * are ERROR_BYPASS_CFG CRC, DATA_ID and ECC (sheet 075).
 */
/* HW-VERIFY(csi): ERROR_BYPASS_CFG ECC (bit 1) is the bypass that turns an unrecoverable header ECC error from "stop the frame and the stream" into "stop the frame, keep the stream"; TI: TRM 12.7.1.3.8.6 (no bypass: the stream stops) and 12.7.1.3.8.7 (bypass mode: the stream continues) do not name the bit, sheet 74 ERROR_BYPASS_CFG ECC says "CRC errors in packets are signalled ... the data is still passed" (the CRC text copied) and "Currently not fully supported"; check: with TI's OV5640 overlay on CSI_RX_IF2 corrupt a header (swap two data lanes' polarity for a moment, or a sensor test mode with bad ECC) once with ERROR_BYPASS_CFG (0x04524010) 0 and once with 2: HEADER_ECC_IRQ (bit 5 of 0x04524028) both times, STREAM0_STATUS (0x04524104) bit 31 clear only with 0 means the model is right */
static bool csi2rx_stream_error(TIJ784S4Csi2RxState *s, int n, uint32_t err,
                                bool out)
{
    uint32_t byp = R(CSIRX_ERROR_BYPASS_CFG);
    bool stop = ((err & ERROR_PAYLOAD_CRC) && !(byp & BYPASS_CRC)) ||
                ((err & ERROR_DATA_ID) && !(byp & BYPASS_DATA_ID)) ||
                ((err & ERROR_HEADER_ECC) && !(byp & BYPASS_ECC));

    if (stop) {
        R(CSIRX_STREAM_STATUS(n)) &= ~STREAM_STATUS_RUNNING;
        return false;
    }
    return out && !(err & ERROR_HEADER_ECC);
}

/*
 * The shim's re-formatting (TRM 12.7.1.3.1: the data lands in memory in
 * the organisation other IPs expect, "the data type must be programmed"
 * for it; 12.7.1.3.5 Figures 12-517 to 12-523; sheet 74 DMACNTX_j
 * YUV422_MODE_CFG, PCK12_CFG).  A DMA context stores the samples of its
 * data type (DATTYP_CFG, the channel's) unpacked from the CSI-2 line
 * (MIPI CSI-2 packing: RAW10/12/14 and YUV422-10 the 8 MSBs of each
 * sample of a group in one byte each, then their LSBs; RAW6/7 and RGB666
 * a little-endian bit stream; RGB as 16- or 24-bit little-endian words),
 * LSB-aligned and zero-extended (TRM 12.7.1.3.8.14 "LSB alignment only")
 * in a container of the figures' size: one byte for RAW6-8 and
 * YUV422-8 (the line as received), 16 bits for RAW10-16, YUV422-10 and
 * RGB444/555/565, 32 bits for RAW20, RGB666 and RGB888 (Figures 12-521,
 * 12-522, 12-518).  RAW12 with PCK12_CFG is stored packed: its 12-bit
 * samples as a little-endian bit stream, the line's last byte
 * zero-extended (Figure 12-523).  YUV422 8- and 10-bit put each group of
 * four samples (U0 Y0 V0 Y1 as received) in the YUV422_MODE_CFG order
 * (Figures 12-517, 12-518).  Other data types (embedded, user defined,
 * legacy YUV420) are stored as received.
 */
/* HW-VERIFY(csi): the DMACNTX_j YUV422_MODE_CFG byte swap of Figure 12-517 applies only to a context whose DATTYP_CFG is a YUV422 type (1Eh for the 8-bit lines of the model's source), a context with another data type stores the bytes as received whatever YUV422_MODE_CFG holds; TI: TRM 12.7.1.3.1 says the data type must be programmed for the re-formatting to be correct, sheet 74 DMACNTX_j YUV422_MODE_CFG is named "yuv422 mode" and resets to 3h; TI's Linux j721e-csi2rx.c ti_csi2rx_setup_shim writes YUV422_MODE_CFG only for the YUV formats and leaves it 0 (the full swap of 00) for RAW, which would scramble RAW captures if it applied; check: with TI's OV5640 overlay on CSI_RX_IF2 streaming UYVY, capture once with DMACNTX0 (0x04520020) = 0x8000001E | (n << 26) for n = 0-3 and compare the byte order with Figure 12-517; then capture a RAW8 mode of a sensor with TI's Linux (DMACNTX0 YUV422_MODE_CFG 0): the bytes in the sensor's order means the model is right */
/* HW-VERIFY(csi): the shim's memory container is set by the context's data type (Figures 12-518 to 12-523: 8 bits for RAW6-8, 16 for RAW10-16, YUV422-10 and RGB444-565, 32 for RAW20, RGB666 and RGB888), not by DMACNTX_j SIZE_CFG, which with NUM_PIXELS sets the width of the unpacking shift (Table 12-467: RAW8 dual SIZE 1, quad 2, yet Figure 12-521 keeps RAW8 a byte a pixel); a SIZE_CFG outside Table 12-467 for the data type is logged and stores as the figures; TI: sheet 74 SIZE_CFG "data size shift when unpacking, 00=8, 01=16, 10=32", Table 12-467 per format and pixel mode, TI Linux j721e-csi2rx.c sets SIZE_CFG = size + (pix_per_clk >> 1) and plans RAW8 at 8 bits a pixel, RAW10/12 at 16, RGB888 at 32; check: on an EVM capture a RAW10 sensor mode with TI's Linux (bytesperline 2 x width): each 16-bit word 0-3FFh; then RAW8 dual (SIZE_CFG 1, STREAM0_CFG NUM_PIXELS 1): one byte a pixel */
/* HW-VERIFY(csi): the CSI-2 wire packing the shim unpacks: RAW16 two bytes a pixel low byte first, RAW20 two pixels in five bytes (P0[19:12], P0[11:4], P1[19:12], P1[11:4], then P0[3:0] | P1[3:0] << 4), RGB444 and RGB555 as RGB565 words with the colours in the fields' top bits (Figure 12-522 stores 0000RRRRGGGGBBBB and 0RRRRRGGGGGBBBBB); TI: TRM 12.7.1.1.1 names the formats (MIPI CSI-2 v1.3, partial v2.0), 12.7.1.3.5 gives only the memory side; check: on an EVM with a sensor sending a RAW16 (or RGB444/555) test pattern of known values, capture one line with TI's Linux and compare each 16-bit word with the pattern */
#define CSI_DT_YUV422_8         0x1e
#define CSI_DT_YUV422_10        0x1f
#define CSI_DT_RAW12            0x2c
#define   SHIM_DMACNTX_YUV422(v)  (((v) >> 26) & 3)
#define   SHIM_DMACNTX_SIZE(v)    (((v) >> 20) & 3)
#define   SHIM_DMACNTX_PCK12      BIT(18)

/*
 * Memory sample k of a group of four is the group's received sample
 * csi_yuv422_order[mode][k] (0 U0, 1 Y0, 2 V0, 3 Y1); TRM Figure 12-517:
 * MODE 11 Y1 V0 Y0 U0, 10 Y1 U0 Y0 V0, 01 V0 Y1 U0 Y0, 00 U0 Y1 V0 Y0
 * (bits 31-0); Figure 12-518 the same with 16-bit samples.
 */
static const uint8_t csi_yuv422_order[4][4] = {
    { 1, 2, 3, 0 },     /* 00: Y0 V0 Y1 U0 */
    { 1, 0, 3, 2 },     /* 01: Y0 U0 Y1 V0 */
    { 2, 1, 0, 3 },     /* 10: V0 Y0 U0 Y1 */
    { 0, 1, 2, 3 },     /* 11: as received */
};

/*
 * The bits of one unpacked sample of data type @dt (a YUV422 sample is
 * one component, two a pixel) and the bytes of its memory container; 0
 * bits: stored as received.
 */
static void csi_dt_sample(uint32_t dt, unsigned *bits, unsigned *cbytes)
{
    static const struct {
        uint8_t dt, bits, cbytes;
    } t[] = {
        { 0x1f, 10, 2 },    /* YUV422 10-bit */
        { 0x20, 12, 2 },    /* RGB444 */
        { 0x21, 15, 2 },    /* RGB555 */
        { 0x22, 16, 2 },    /* RGB565 */
        { 0x23, 18, 4 },    /* RGB666 */
        { 0x24, 24, 4 },    /* RGB888 */
        { 0x28, 6, 1 },     /* RAW6 */
        { 0x29, 7, 1 },     /* RAW7 */
        { 0x2b, 10, 2 },    /* RAW10 */
        { 0x2c, 12, 2 },    /* RAW12 */
        { 0x2d, 14, 2 },    /* RAW14 */
        { 0x2e, 16, 2 },    /* RAW16 */
        { 0x2f, 20, 4 },    /* RAW20 */
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        if (t[i].dt == dt) {
            *bits = t[i].bits;
            *cbytes = t[i].cbytes;
            return;
        }
    }
    *bits = 0;
    *cbytes = 1;
}

/*
 * The SIZE_CFG values Table 12-467 gives a data type (bit n: SIZE_CFG n,
 * over its pixel modes); 0: the table does not name it.
 */
static unsigned csi_dt_sizes(uint32_t dt)
{
    if (dt == CSI_DT_YUV422_8 || dt == 0x18 || dt == 0x1a) {
        return BIT(0);                  /* YUV422-8, YUV420-8 */
    }
    if (dt == CSI_DT_YUV422_10 || dt == 0x19) {
        return BIT(1);                  /* YUV422-10, YUV420-10 */
    }
    if (dt == 0x2a || dt == 0x28 || dt == 0x29 ||
        (dt >= 0x30 && dt <= 0x37)) {
        return BIT(0) | BIT(1) | BIT(2);    /* RAW6-8, user 8-bit */
    }
    if (dt >= 0x2b && dt <= 0x2e) {
        return BIT(1) | BIT(2);         /* RAW10-16 */
    }
    return dt == 0x2f ? BIT(2) : 0;     /* RAW20 */
}

/* The frame being stored for one DMA context (csi2rx_fill()) */
typedef struct CsiFill {
    uint32_t frame;         /* frame number, moves the pattern */
    uint32_t dt;            /* the context's data type */
    unsigned bits, cbytes;  /* csi_dt_sample() */
    unsigned order;         /* YUV422_MODE_CFG, 3 for other types */
    bool pck12;             /* RAW12 stored packed */
    uint32_t wire_line;     /* bytes of a line on the link */
    uint32_t samples;       /* samples of a line */
    uint32_t mem_line;      /* bytes of a line in memory */
} CsiFill;

/*
 * Byte @p of a frame as the source sends it: the model's pattern (not
 * TI's), YUV422-8 U 0x80, V 0x90 and the luma a ramp of the byte offset
 * in the frame plus 4 a frame; a channel of another data type sends the
 * same bytes.
 */
static uint8_t csi_wire_byte(uint64_t p, uint32_t frame)
{
    if (p & 1) {
        return (uint8_t)((p >> 1) + frame * 4);
    }
    return (p & 2) ? 0x90 : 0x80;
}

/* @nbits bits from bit @bit of line @line's bytes from @base on, LE */
static uint32_t csi_wire_bits(const CsiFill *f, uint64_t line, uint32_t base,
                              uint32_t bit, unsigned nbits)
{
    uint64_t p = line * f->wire_line + base;
    uint32_t v = 0;

    for (unsigned k = 0; k < nbits; k++, bit++) {
        if (csi_wire_byte(p + bit / 8, f->frame) & BIT(bit % 8)) {
            v |= BIT(k);
        }
    }
    return v;
}

/* Sample @i of line @line unpacked from the link's bytes (MIPI CSI-2) */
static uint32_t csi_wire_sample(const CsiFill *f, uint64_t line, uint32_t i)
{
    uint64_t p = line * f->wire_line;
    unsigned b = f->bits, g, gb;

    switch (b) {
    case 6:
    case 7:
    case 18:                    /* a little-endian bit stream */
        return csi_wire_bits(f, line, 0, i * b, b);
    case 10:
    case 12:
    case 14:
        if (f->dt >= 0x20 && f->dt <= 0x22) {
            break;              /* RGB444/555: a 16-bit word */
        }
        /* g samples: g MSB bytes, then their (b - 8)-bit LSBs */
        g = b == 12 ? 2 : 4;
        gb = g * b / 8;
        return csi_wire_byte(p + i / g * gb + i % g, f->frame) << (b - 8) |
               csi_wire_bits(f, line, i / g * gb + g, (i % g) * (b - 8),
                             b - 8);
    case 20:                    /* RAW20: 2 pixels in 5 bytes */
        return csi_wire_byte(p + i / 2 * 5 + i % 2 * 2, f->frame) << 12 |
               csi_wire_byte(p + i / 2 * 5 + i % 2 * 2 + 1, f->frame) << 4 |
               csi_wire_bits(f, line, i / 2 * 5 + 4, (i % 2) * 4, 4);
    case 24:                    /* RGB888: B G R */
        return csi_wire_byte(p + i * 3, f->frame) |
               csi_wire_byte(p + i * 3 + 1, f->frame) << 8 |
               csi_wire_byte(p + i * 3 + 2, f->frame) << 16;
    }
    /* 16-bit little-endian words: RAW16, RGB565, RGB555, RGB444 */
    {
        uint32_t w = csi_wire_byte(p + i * 2, f->frame) |
                     csi_wire_byte(p + i * 2 + 1, f->frame) << 8;

        if (f->dt == 0x20) {    /* RGB444: R 15:12, G 10:7, B 4:1 */
            return (w >> 12 & 0xf) << 8 | (w >> 7 & 0xf) << 4 |
                   (w >> 1 & 0xf);
        }
        if (f->dt == 0x21) {    /* RGB555: R 15:11, G 10:6, B 4:0 */
            return (w >> 11 & 0x1f) << 10 | (w >> 6 & 0x1f) << 5 |
                   (w & 0x1f);
        }
        return w;
    }
}

/* TIBcdmaCsiFill: the bytes the shim stores, from byte @off of the frame */
static void csi2rx_fill(void *opaque, uint8_t *buf, size_t n, uint64_t off)
{
    const CsiFill *f = opaque;

    for (size_t i = 0; i < n; i++, off++) {
        uint64_t line = off / f->mem_line;
        uint32_t b = off % f->mem_line, k;

        if (f->pck12) {
            uint32_t bit = b * 8, s = bit / 12, v = 0;

            for (uint32_t j = 0; j < 2; j++) {
                if (s + j < f->samples) {
                    v |= csi_wire_sample(f, line, s + j) << (12 * j);
                }
            }
            buf[i] = v >> (bit % 12);
        } else if (!f->bits) {
            /* as received; YUV422-8 in its mode's byte order */
            k = f->order == 3 ? b :
                (b & ~3U) | csi_yuv422_order[f->order][b & 3];
            buf[i] = csi_wire_byte(line * f->wire_line + k, f->frame);
        } else {
            k = b / f->cbytes;
            if (f->dt == CSI_DT_YUV422_10) {
                k = (k & ~3U) | csi_yuv422_order[f->order][k & 3];
            }
            buf[i] = k < f->samples ?
                     csi_wire_sample(f, line, k) >> (8 * (b % f->cbytes)) :
                     0;
        }
    }
}

/*
 * Set @f up for context value @cntx storing a line of @wire_line bytes
 * (CSI_SRC_PIXELS pixels) of the source's frame @frame; returns the bytes
 * of a line in memory.
 */
static uint32_t csi2rx_fill_init(CsiFill *f, uint32_t cntx,
                                 uint32_t wire_line, uint32_t frame)
{
    uint32_t dt = SHIM_DMACNTX_DT(cntx);

    memset(f, 0, sizeof(*f));
    f->frame = frame;
    f->dt = dt;
    f->wire_line = wire_line;
    csi_dt_sample(dt, &f->bits, &f->cbytes);
    f->order = (dt == CSI_DT_YUV422_8 || dt == CSI_DT_YUV422_10) ?
               SHIM_DMACNTX_YUV422(cntx) : 3;
    if (!f->bits) {
        f->mem_line = wire_line;
        return f->mem_line;
    }
    f->samples = CSI_SRC_PIXELS * (dt == CSI_DT_YUV422_10 ? 2 : 1);
    f->pck12 = dt == CSI_DT_RAW12 && (cntx & SHIM_DMACNTX_PCK12);
    f->mem_line = f->pck12 ? DIV_ROUND_UP(f->samples * 12, 8) :
                  f->samples * f->cbytes;
    return f->mem_line;
}

/*
 * The frame source's errors (property error-inject, the model's, not TI's:
 * a link with a faulty sensor; docs/j784s4/blocks/camera/model.md).  Each set
 * bit puts
 * one error into every frame: CRC a payload CRC error in the first line,
 * ECC an uncorrectable ECC error in the first line's header, DATA_ID a
 * first line with a reserved data type, SOTHS a start-of-transmission
 * error on the physical lane of logical data lane 0.
 */
#define CSI_INJ_CRC             BIT(0)
#define CSI_INJ_ECC             BIT(1)
#define CSI_INJ_DATA_ID         BIT(2)
#define CSI_INJ_SOTHS           BIT(3)
/*
 * The packet faults that only raise their flag (sheet 075 ERROR_IRQS):
 * CORR_ECC a single-bit header ECC error the receiver corrects, SP_INVALID
 * a reserved short packet in the blanking, LP_NO_PAYLOAD a long packet
 * header with no payload, TRUNC_PACKET a first line with too few bytes
 * for its WC, TRUNC_HDR a header cut short, FIFO_OVF the front FIFO and
 * the stream FIFOs overflowing.  INFO: the lanes going to ULPS and back
 * in the blanking, a deskew sequence, a header with non-zero ECC spare
 * bits and a generic short packet (sheet 075 INFO_IRQS).
 */
#define CSI_INJ_CORR_ECC        BIT(4)
#define CSI_INJ_SP_INVALID      BIT(5)
#define CSI_INJ_LP_NO_PAYLOAD   BIT(6)
#define CSI_INJ_TRUNC_PACKET    BIT(7)
#define CSI_INJ_TRUNC_HDR       BIT(8)
#define CSI_INJ_FIFO_OVF        BIT(9)
#define CSI_INJ_INFO            BIT(10)

/*
 * The protocol block's error handling for one frame (TRM 12.7.1.3.8.6-7,
 * sheet 075 ERROR_IRQS, ERROR_BYPASS_CFG, ERROR_DEBUG, DPHY_ERR_STATUS_IRQ).
 * A header ECC, reserved DT or payload CRC error raises its ERROR_IRQS
 * bit and captures the packet's word count, VC and DT in ERROR_DEBUG.
 * Without bypass the frame is dropped and the streams stop; with its
 * ERROR_BYPASS_CFG bit a CRC or DT error passes the data on and an ECC
 * error drops the frame but keeps the streams running.  *@stop is set
 * when the streams stop; returns true when the frame is dropped.
 */
static bool csi2rx_frame_errors(TIJ784S4Csi2RxState *s, bool *stop)
{
    uint32_t inj = s->error_inject;
    uint32_t bypass = R(CSIRX_ERROR_BYPASS_CFG);
    bool drop = false;

    *stop = false;
    /* HW-VERIFY(csi): a corrected header ECC error, a reserved short packet, a long packet with no payload or too few bytes, a truncated header, a front or stream FIFO overflow set only their ERROR_IRQS bit (HEADER_CORRECTED_ECC, SP_INVALID_RCVD, FRONT_LP_NO_PAYLOAD, PROT_TRUNCATED_PACKET, FRONT_TRUNC_HDR, FRONT_FIFO_OVERFLOW, STREAMn_FIFO_OVERFLOW): ERROR_DEBUG is kept, the frame still reaches the DMA and no stream stops; ULPS entry/exit, deskew, non-zero ECC spares and a generic short packet set only INFO_IRQS SLEEP, WAKEUP, DESKEW_ENTRY, ECC_SPARES_NONZERO, SP_GENERIC_RCVD; TI: TRM 12.7.1.3.8.6-7 stop or drop the frame only for header DT/ECC and payload CRC errors, sheet 74 ERROR_DEBUG names only CRC/ECC/Data ID, ECC_SPARES_NONZERO "the core will continue to operate as normal", silent on the rest; check: on an EVM with a CSI-2 pattern generator on CSI_RX_IF0 sending a long packet shorter than its WC in the first line of each frame, read ERROR_IRQS (0x04504028) bit 11, ERROR_DEBUG (0x04504074) and STREAM0_STATUS (0x04504104) bit 31 and count the frames captured: bit 11 set, ERROR_DEBUG unchanged, bit 31 set and every frame captured mean the model is right */
    if (inj & CSI_INJ_CORR_ECC) {
        R(CSIRX_ERROR_IRQS) |= ERROR_CORRECTED_ECC;
    }
    if (inj & CSI_INJ_SP_INVALID) {
        R(CSIRX_ERROR_IRQS) |= ERROR_SP_INVALID;
    }
    if (inj & CSI_INJ_LP_NO_PAYLOAD) {
        R(CSIRX_ERROR_IRQS) |= ERROR_LP_NO_PAYLOAD;
    }
    if (inj & CSI_INJ_TRUNC_PACKET) {
        R(CSIRX_ERROR_IRQS) |= ERROR_TRUNCATED_PACKET;
    }
    if (inj & CSI_INJ_TRUNC_HDR) {
        R(CSIRX_ERROR_IRQS) |= ERROR_TRUNC_HDR;
    }
    if (inj & CSI_INJ_FIFO_OVF) {
        R(CSIRX_ERROR_IRQS) |= ERROR_FRONT_FIFO_OVF;
        for (int n = 0; n < CSIRX_STREAMS; n++) {
            if (!(R(CSIRX_STREAM_STATUS(n)) & STREAM_STATUS_RUNNING)) {
                continue;
            }
            /* a stream that takes any of the source's channels */
            for (uint32_t i = 0; i < s->src_n; i++) {
                if (csi2rx_stream_takes(s, n, i)) {
                    R(CSIRX_ERROR_IRQS) |= ERROR_STREAM_FIFO_OVF(n);
                    break;
                }
            }
        }
    }
    if (inj & CSI_INJ_INFO) {
        R(CSIRX_INFO_IRQS) |= INFO_SLEEP | INFO_WAKEUP | INFO_DESKEW_ENTRY |
                              INFO_ECC_SPARES_NONZERO | INFO_SP_GENERIC_RCVD;
    }
    if (inj & CSI_INJ_SOTHS) {
        /* HW-VERIFY(csi): an ErrSotHS on a lane sets that physical lane's DLn_ERRSOTHS_IRQ in DPHY_ERR_STATUS_IRQ (DL0-3 = the DPHY_RX's physical data lanes, the lane STATIC_CFG DL0_MAP gives for logical lane 0) and the packet is still received (D-PHY: ErrSotHS is the recoverable SoT error); TI: sheet 74 names the bits per data lane, not whether the lane is logical or physical, and the TRM is silent on the packet; check: on an EVM, with TI's OV5640 overlay (2 lanes, DL0_MAP 1, DL1_MAP 2) on CSI_RX_IF2, swap the maps in STATIC_CFG (0x04524008) before START and read 0x0452404C: errors on bit 8 and 12 together, or none, say nothing; a bit pattern that follows the swap means the bits are logical */
        uint32_t phys = STATIC_DL_MAP(R(CSIRX_STATIC_CFG), 0);

        if (phys >= 1 && phys <= 4) {
            R(CSIRX_DPHY_ERR_STATUS_IRQ) |= DPHY_ERR_SOTHS(phys - 1);
        }
    }
    if (inj & CSI_INJ_ECC) {
        R(CSIRX_ERROR_IRQS) |= ERROR_HEADER_ECC;
        R(CSIRX_ERROR_DEBUG) = (s->src_bytes[0] << 16) |
                               (s->src_vc[0] << 6) | s->src_dt[0];
        drop = true;
        *stop |= !(bypass & BYPASS_ECC);
    }
    if (inj & CSI_INJ_DATA_ID) {
        R(CSIRX_ERROR_IRQS) |= ERROR_DATA_ID;
        R(CSIRX_ERROR_DEBUG) = (s->src_bytes[0] << 16) |
                               (s->src_vc[0] << 6) | CSI_SRC_DT_RESERVED;
        if (!(bypass & BYPASS_DATA_ID)) {
            drop = true;
            *stop = true;
        }
    }
    if (inj & CSI_INJ_CRC) {
        R(CSIRX_ERROR_IRQS) |= ERROR_PAYLOAD_CRC;
        R(CSIRX_ERROR_DEBUG) = (s->src_bytes[0] << 16) |
                               (s->src_vc[0] << 6) | s->src_dt[0];
        if (!(bypass & BYPASS_CRC)) {
            drop = true;
            *stop = true;
        }
    }
    return drop;
}

/* Stream1 is the loopback output to the CSI_TX_IFs (TRM 12.7.1.3.1). */
#define CSI_LOOPBACK_STREAM     1

static void csi2rx_frame_tick(void *opaque)
{
    TIJ784S4Csi2RxState *s = opaque;
    bool sent = false, overflow = false;
    uint32_t err = 0, chans = 0;
    bool lb = false, lb_whole = false, lb_bad = false;

    if (!csi2rx_any_running(s)) {
        return;
    }
    if (csi2rx_link_up(s)) {
        bool err_stop;
        bool err_drop = csi2rx_frame_errors(s, &err_stop);
        uint32_t last_vc = s->src_vc[0];

        for (uint32_t i = 0; i < s->src_n; i++) {
            if (csi2rx_src_on_vc(s, s->src_vc[i]) == (int)i) {
                last_vc = s->src_vc[i];     /* the last VC's FE comes last */
            }
        }

        s->fnum = s->fnum % 0xffff + 1;
        /* FS, the lines, FE: the protocol block's view (sheet 075) */
        R(CSIRX_INFO_IRQS) |= INFO_SP_RCVD | INFO_LP_RCVD;
        R(CSIRX_INTEGRATION_DEBUG) = (1u << 28) |   /* WAIT_FOR_PACKET */
                                     (last_vc << 22) |
                                     (CSI_SRC_DT_FE << 16) | s->fnum;
        /*
         * A bad first line packet (property inject-error): its error flag
         * and, for a CRC, ECC or Data ID error, its header in ERROR_DEBUG
         * (TRM 12.7.1.3.8.6-7 "capture the associated VC, DT and WC").
         */
        err = s->inject_error & ERROR_PACKET_ALL;
        s->inject_error = 0;
        R(CSIRX_ERROR_IRQS) |= err;
        if (err & ~ERROR_HEADER_CORR_ECC) {
            R(CSIRX_ERROR_DEBUG) = (s->src_bytes[0] << 16) |
                                   (s->src_vc[0] << 6) |
                                   ((err & ERROR_DATA_ID) ?
                                    CSI_SRC_DT_RESERVED : s->src_dt[0]);
        }
        /*
         * Each stream: its monitor once for the frames of the VCs it
         * processes, then the channels it outputs.  A packet error is in
         * the first channel's line; the model drops or stops the whole
         * frame period of a stream it hits (the model's choice).
         */
        for (int n = 0; n < CSIRX_STREAMS; n++) {
            uint32_t vcs = csi2rx_stream_vcs(s, n), takes = 0;
            bool o;

            if (!(R(CSIRX_STREAM_STATUS(n)) & STREAM_STATUS_RUNNING) ||
                !vcs) {
                continue;
            }
            for (uint32_t i = 0; i < s->src_n; i++) {
                if (csi2rx_stream_takes(s, n, i)) {
                    takes |= BIT(i);
                }
            }
            o = csi2rx_stream_frame(s, n, s->fnum, vcs) && takes &&
                !err_drop;
            if (err_stop && (takes & BIT(0))) {
                /* TRM 12.7.1.3.8.6: the stream stops */
                R(CSIRX_STREAM_STATUS(n)) &= ~STREAM_STATUS_RUNNING;
            }
            if (err && (vcs & BIT(s->src_vc[0]))) {
                o = csi2rx_stream_error(s, n, err, o);
            }
            if (o) {
                chans |= takes;
            }
            if (n == CSI_LOOPBACK_STREAM && takes) {
                lb = true;
                lb_whole = o;
                /* a payload CRC, header ECC or Data ID error */
                lb_bad = err != 0 ||
                         (s->error_inject & (CSI_INJ_CRC | CSI_INJ_ECC |
                                             CSI_INJ_DATA_ID));
            }
        }
    }
    /*
     * The loopback leaves the CSI2 core before the shim: the pixel
     * interface reset and the DMA contexts below do not gate it.
     */
    /* HW-VERIFY(csi): a CSI_RX_IF's Stream1 (STREAM1_CTRL started, DATA_CFG taking the frame) feeds the CSI_TX_IF loopback whatever the shim's CNTL PIXEL_RESET and DMACNTX_j hold, one frame per received frame, a frame with a packet error flagged as bad; TI: TRM 12.7.1.3.1 "Stream1 (unlimited channel contexts, minimal buffering) streams an optional loopback output to CSI_TX_IF controller", 5.5.6.3 "retransmit the video stream of any of the three CSI_RX modules", silent on the shim's part; check: on an EVM stream TI's OV5640 overlay on CSI_RX_IF2 with STREAM1 started (0x04524200 = 1) and the shim CNTL 0x04520010 PIXEL_RESET (bit 0) 0, CSI_RX_LOOPBACK 0x001043f0 = 0x2 and CSI_TX_IF0 CONTROL1 0x0440002c = 0x10001: CSI_TX_IF0 IRQ 0x04404008 bit 0 set means the model is right */
    if (lb && s->loopback) {
        s->loopback(s->loopback_opaque, s->instance, lb_whole, lb_bad);
    }
    if (!(R(SHIM_CNTL) & SHIM_CNTL_PIXEL_RESET)) {
        chans = 0;              /* the pixel interface is held in reset */
    }
    for (int j = 0; chans && s->bcdma && j < 32; j++) {
        uint32_t cntx = R(SHIM_DMACNTX(j));
        int i = csi2rx_cntx_takes(s, j, chans);

        if (i >= 0) {
            CsiFill f;
            uint32_t mem_line = csi2rx_fill_init(&f, cntx, s->src_bytes[i],
                                                 s->frame);
            bool took = ti_bcdma_csi_frame(s->bcdma,
                                           CSI_PSIL_THREAD(s->instance, j),
                                           CSI_SRC_LINES, mem_line,
                                           csi2rx_fill, &f);

            sent |= took;
            overflow |= !took;
        }
    }
    if (sent) {
        s->frame++;
    }
    /*
     * A context whose frame the DMA did not take (no paired, enabled
     * channel or no free descriptor: PSI-L back-pressure) overflows the
     * shim's PSI-L FIFO: the INTD's fifo_overflow source (sheet 075
     * STATUS_LEVEL/PULSE_FIFO_OVERFLOW; TRM Table 12-463 CSI_LEVEL_0
     * "PSI_L fifo overflow").  The protocol enforcer (TRM 12.7.1.3.6.2)
     * drops the frame's data and closes the context; the next frame start
     * flows again: frames being whole in the model, the frame is dropped
     * and the next one goes out as usual.
     */
    /* HW-VERIFY(csi): a frame the BCDMA does not take on an enabled DMACNTX context (rchan disabled, paused or not paired, or its ring empty: RX_STARVATION) sets INTD STATUS_LEVEL/PULSE bit 0 (fifo_overflow) at that frame, and the next frame with a free descriptor is received whole; TI: TRM 12.7.1.3.6.2 describes the enforcer after a "FIFO overflow" without saying what overflows it, Table 12-463 names "PSI_L fifo overflow", sheet 74 the INTD bit; how long the shim's FIFO holds data under back-pressure is not said; check: with TI's OV5640 overlay on CSI_RX_IF2 streaming and the INTD level enable bit 0 (0x04528100) set, stop queueing buffers to /dev/video0 for a second, then read 0x04528500: bit 0 set means the model is right, and the next queued buffer holds a whole frame */
    if (overflow) {
        R(INTD_STATUS_LEVEL) |= INTD_FIFO_OVERFLOW;
        R(INTD_STATUS_PULSE) |= INTD_FIFO_OVERFLOW;
    }
    csi2rx_update(s);
    csi2rx_frame_arm(s);
}

static void csi2rx_stream_ctrl(TIJ784S4Csi2RxState *s, int n, uint32_t v)
{
    uint32_t *st = &R(CSIRX_STREAM_STATUS(n));

    /*
     * START runs the stream; STOP, ABORT and SOFT_RST end it (sheet 075
     * STREAMn_CTRL, TRM 12.7.1.3.8.4).  Linux stops with STOP and waits
     * for STATUS bit 31 to clear (cdns-csi2rx.c:483-490).  With no link
     * the stream stops at once.
     */
    /* HW-VERIFY(csi): STREAMn_CTRL STOP, ABORT and SOFT_RST clear STREAMn_STATUS bit 31 (RUNNING) within the write, STOP also in the middle of a frame; TI: workbook sheet 74 STREAMn_CTRL STOP raises stream_stop_irq once the stop has finished, and TRM 12.7.1.3.8.4; how long the stop operation takes is not said; check: with a streaming sensor (TI's OV5640 overlay on CSI_RX_IF2) write 2 to STREAM0_CTRL at 0x04524100 and read STREAM0_STATUS at 0x04524104 at once and again after 40 ms: bit 31 clear at the first read means the model is right; set until the frame ends means software must poll, as cdns-csi2rx.c:483-490 does */
    if (v & (STREAM_CTRL_STOP | STREAM_CTRL_ABORT | STREAM_CTRL_SOFT_RST)) {
        *st &= ~STREAM_STATUS_RUNNING;
        /*
         * Sheet 075 STREAMn_CTRL: stream_stop_irq / stream_abort_irq come
         * once the operation has finished (INFO_IRQS STREAMn_STOP_IRQ, _ABORT_IRQ).
         * The model's frames take no time (csi2rx_frame_tick()), so a
         * STOP always comes in blanking and completes at once.
         */
        if (v & STREAM_CTRL_ABORT) {
            R(CSIRX_INFO_IRQS) |= INFO_STREAM_ABORT(n);
        } else if (v & STREAM_CTRL_STOP) {
            R(CSIRX_INFO_IRQS) |= INFO_STREAM_STOP(n);
        }
        if (v & STREAM_CTRL_SOFT_RST) {
            /*
             * TRM 12.7.1.3.8.5: SOFT_RST clears the stream "to the stop
             * state and reset[s] all the stream state machines and FIFO"
             * (sheet 075: "this stream registers/FIFO"; the configuration
             * is kept, csi-indep beh/soft-reset-keeps-cfg): the FIFO's
             * peak fill level, the frame capture counter's state (back
             * to waiting for FRAME_COUNT_START) and a monitor timer count
             * in progress.
             */
            R(CSIRX_STREAM_FIFO_FILL(n)) &= ~0x3ffu;
            csi2rx_fcc_enable(s, n, R(CSIRX_STREAM_FCC_CTRL(n)) & FCC_EN);
            s->mon_deadline[n] = -1;
            csi2rx_mon_timer_arm(s);
        }
    } else if (v & STREAM_CTRL_START) {
        *st |= STREAM_STATUS_RUNNING;
        csi2rx_frame_arm(s);
    }
}

/*
 * -d unimp: what a write would make the hardware do that the model does
 * not.  The INTD (0x8000-0x8fff) and STREAMn_CTRL.STOP are modelled in
 * full and not logged; START runs the stream status only.
 */
static void csi2rx_log_unimp(TIJ784S4Csi2RxState *s,
                             const TIJ784S4CsiReg *r, hwaddr off,
                             uint32_t v)
{
    if ((off >= 0x8000 && off < 0x9000) || off == CSIRX_ERROR_BYPASS_CFG ||
        off == CSIRX_DPHY_ERR_STATUS_IRQ || off == CSIRX_DPHY_ERR_IRQ_MASK) {
        return;
    }
    for (int n = 0; n < CSIRX_STREAMS; n++) {
        if (off != CSIRX_STREAM_CTRL(n)) {
            continue;
        }
        if (v & STREAM_CTRL_ABORT) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-csi2rx: stream %d ABORT: "
                          "status cleared; frames take no time, so no "
                          "line is cut (not modelled)\n", n);
        } else if (v & STREAM_CTRL_START) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-csi2rx: stream %d START: "
                          "STATUS.RUNNING; %s; no D-PHY timing (not "
                          "modelled)\n", n,
                          s->test_pattern ? "frames are the model's source "
                          "(source VC:DT, 640x480, 30/s)" :
                          "no frames (test-pattern=off)");
        }
        return;
    }
    if (off == CSIRX_SOFT_RESET) {
        if (v & 3) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-csi2rx: SOFT_RESET 0x%x: "
                          "streams stopped, protocol state cleared; no "
                          "D-PHY byte FIFO to reset (not modelled)\n", v);
        }
        return;
    }
    qemu_log_mask(LOG_UNIMP, "ti-j784s4-csi2rx: %s (0x%" HWADDR_PRIx
                  ") = 0x%x: stored, its function not modelled\n",
                  r->name, off, v);
}

static void csi2rx_write(void *opaque, hwaddr off, uint64_t val,
                         unsigned size)
{
    TIJ784S4Csi2RxState *s = opaque;
    uint32_t v = val;
    hwaddr store = intd_store(off);
    const TIJ784S4CsiReg *r = csi_find(ti_csi2rx_regs,
                                       ARRAY_SIZE(ti_csi2rx_regs), off);
    uint32_t old;

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of unknown offset 0x%"
                      HWADDR_PRIx " value 0x%x\n", __func__, off, v);
        csi2rx_invalid_access(s, off);
        return;
    }

    old = s->regs[store / 4];
    s->regs[store / 4] = csi_apply(r, old, v);
    csi2rx_log_unimp(s, r, off, v);

    switch (off) {
    case SHIM_VP0:
    case SHIM_VP1:
        /*
         * Sheet 075 VPn EN_CFG "When 1 prevents Writing rest of fields",
         * IH_CFG/IW_CFG "writes blocked when vp_en_cfg=1".
         */
        if (old & SHIM_VP_EN_CFG) {
            s->regs[store / 4] = (old & ~SHIM_VP_EN_CFG) |
                                 (v & SHIM_VP_EN_CFG);
        }
        break;
    case SHIM_DMACNTX(0) ... SHIM_DMACNTX(31):
        if ((off - SHIM_DMACNTX(0)) % 0x20 == 0 &&
            csi_dt_sizes(SHIM_DMACNTX_DT(v)) &&
            !(csi_dt_sizes(SHIM_DMACNTX_DT(v)) &
              BIT(SHIM_DMACNTX_SIZE(v)))) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-csi2rx%d: DMACNTX_%d "
                          "data type 0x%x with SIZE_CFG %u, not one TRM "
                          "Table 12-467 gives it\n", s->instance,
                          (int)((off - SHIM_DMACNTX(0)) / 0x20),
                          SHIM_DMACNTX_DT(v), SHIM_DMACNTX_SIZE(v));
        }
        break;
    case CSIRX_ASF_INT_STATUS:
        /* a write to the raw or the masked status clears the bit in both */
        R(CSIRX_ASF_INT_RAW_STATUS) &= ~(v & ASF_INT_ALL);
        R(CSIRX_ASF_INT_STATUS) = 0;
        break;
    case CSIRX_ASF_INT_TEST:
        /* sets the event once, in the raw and masked status alike */
        R(CSIRX_ASF_INT_RAW_STATUS) |= v & ASF_INT_ALL;
        break;
    }
    for (int n = 0; n < CSIRX_STREAMS; n++) {
        if (off == CSIRX_STREAM_FCC_CTRL(n) && ((v ^ old) & FCC_EN)) {
            csi2rx_fcc_enable(s, n, v & FCC_EN);
        }
        if (off == CSIRX_STREAM_MON_CTRL(n) && !(v & MON_TIMER_EN) &&
            s->mon_deadline[n] >= 0) {
            /* TIMER_EN cleared: a pending timer interrupt is dropped */
            s->mon_deadline[n] = -1;
            csi2rx_mon_timer_arm(s);
        }
    }

    if (off == CSIRX_SOFT_RESET && (v & 3)) {
        /* FRONT/PROTOCOL soft reset: the streams are reset too. */
        for (int n = 0; n < CSIRX_STREAMS; n++) {
            R(CSIRX_STREAM_STATUS(n)) &= ~STREAM_STATUS_RUNNING;
        }
        /*
         * PROTOCOL (TRM 12.7.1.3.2, 12.7.1.3.8.5: the protocol block's
         * soft reset, for a protocol not in IDLE): its FSM state and last
         * header (INTEGRATION_DEBUG, sheet 075) back to their reset 0.
         */
        if (v & 2) {
            R(CSIRX_INTEGRATION_DEBUG) = 0;
        }
    }
    for (int n = 0; n < CSIRX_STREAMS; n++) {
        if (off == CSIRX_STREAM_CTRL(n)) {
            csi2rx_stream_ctrl(s, n, v);
        }
    }
    csi2rx_update(s);
}

static const MemoryRegionOps csi2rx_ops = {
    .read = csi2rx_read,
    .write = csi2rx_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void csi2rx_reset(DeviceState *dev)
{
    TIJ784S4Csi2RxState *s = TI_J784S4_CSI2RX(dev);

    memset(s->regs, 0, sizeof(s->regs));
    csi_reset_regs(s->regs, ti_csi2rx_regs, ARRAY_SIZE(ti_csi2rx_regs));
    csi2rx_update(s);
    timer_del(s->frame_timer);
    timer_del(s->mon_timer);
    for (int n = 0; n < CSIRX_STREAMS; n++) {
        s->mon_deadline[n] = -1;
    }
    s->frame = 0;
    s->fnum = 0;
    memset(s->fcc, 0, sizeof(s->fcc));
    s->inject_error = 0;
}

static void csi2rx_init(Object *obj)
{
    TIJ784S4Csi2RxState *s = TI_J784S4_CSI2RX(obj);

    memory_region_init_io(&s->iomem, obj, &csi2rx_ops, s,
                          TYPE_TI_J784S4_CSI2RX, TI_CSI2RX_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    for (int i = 0; i < TI_CSI2RX_NUM_IRQS; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq[i]);
    }
    s->frame_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, csi2rx_frame_tick, s);
    s->mon_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, csi2rx_mon_timer_tick, s);
    /*
     * The model's sensor sends a bad packet in its next frame: the
     * ERROR_IRQS bit (4 CRC, 5 header ECC, 6 corrected ECC, 7 Data ID) of
     * the error, settable at run time (qom-set), cleared by that frame.
     */
    object_property_add_uint32_ptr(obj, "inject-error", &s->inject_error,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_add_str(obj, "source", csi2rx_get_source,
                            csi2rx_set_source);
    csi2rx_set_source(obj, "0:1e", &error_abort);
    object_property_add_link(obj, "bcdma", TYPE_TI_J784S4_BCDMA_CSI,
                             (Object **)&s->bcdma,
                             qdev_prop_allow_set_link_before_realize,
                             OBJ_PROP_LINK_STRONG);
    object_property_add_link(obj, "dphy", TYPE_TI_J784S4_DPHY_RX,
                             (Object **)&s->dphy,
                             qdev_prop_allow_set_link_before_realize,
                             OBJ_PROP_LINK_STRONG);
}

static const VMStateDescription vmstate_csi2rx = {
    .name = TYPE_TI_J784S4_CSI2RX,
    .version_id = 4,
    .minimum_version_id = 4,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIJ784S4Csi2RxState, TI_CSI2RX_REG_WORDS),
        VMSTATE_TIMER_PTR(frame_timer, TIJ784S4Csi2RxState),
        VMSTATE_TIMER_PTR(mon_timer, TIJ784S4Csi2RxState),
        VMSTATE_INT64_ARRAY(mon_deadline, TIJ784S4Csi2RxState, CSIRX_STREAMS),
        VMSTATE_UINT32(frame, TIJ784S4Csi2RxState),
        VMSTATE_UINT32(fnum, TIJ784S4Csi2RxState),
        VMSTATE_UINT32_ARRAY(fcc, TIJ784S4Csi2RxState, CSIRX_STREAMS),
        VMSTATE_UINT32(inject_error, TIJ784S4Csi2RxState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property csi2rx_props[] = {
    DEFINE_PROP_UINT32("instance", TIJ784S4Csi2RxState, instance, 0),
    DEFINE_PROP_BOOL("test-pattern", TIJ784S4Csi2RxState, test_pattern,
                     true),
    DEFINE_PROP_UINT32("error-inject", TIJ784S4Csi2RxState, error_inject, 0),
};

static void csi2rx_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, csi2rx_reset);
    device_class_set_props(dc, csi2rx_props);
    dc->vmsd = &vmstate_csi2rx;
    dc->desc = "TI J784S4 CSI_RX_IF (shim, Cadence CSI2RX, INTD)";
}

/* ---- DPHY_RX ---- */

#define DPHY_CMN_SSM                0x0020  /* CMN0_CMN_DIG_TBIT2 */
#define   DPHY_CMN_SSM_EN           BIT(0)
#define   DPHY_CMN_RX_MODE_EN       BIT(10)
#define DPHY_WRAP_LANE              0x1000
#define   DPHY_WRAP_RXCLKACTIVEHSCLK BIT(31)
#define   DPHY_WRAP_CMN_READY       BIT(30)
#define   DPHY_WRAP_PSO_CMN         BIT(24)
#define   DPHY_WRAP_LANE_RSTB_CMN   BIT(23)
/*
 * The isolation (ISO) block at 0xc00: sheet 099 lists none of it; TRM
 * 12.7.2.3.1.5-7 names DPHY_RX_VBUS2APB_ISO_PHY_ISO_CMN_CTRL bits 5 and 8
 * without offsets; TI's Linux cdns-dphy-rx.c:42-48 gives the clock and
 * data lane control registers and bit 0 as their lane-ready bit.
 */
#define DPHY_ISO_BASE               0x0c00
#define DPHY_ISO_END                0x0c40
#define DPHY_ISO_LANE_READY         BIT(0)

/*
 * The ISO lane control register at @off: its lane in DPHY_LANE_CONTROL's
 * layout (0-3 data lanes 0-3, 4 the clock lane; cdns-dphy-rx.c:42-46),
 * -1 for another offset.
 */
static int dphy_iso_lane(hwaddr off)
{
    switch (off) {
    case 0xc10:
        return 4;
    case 0xc14:
        return 0;
    case 0xc20:
        return 1;
    case 0xc30:
        return 2;
    case 0xc3c:
        return 3;
    default:
        return -1;
    }
}

static bool dphy_ready(TIJ784S4DphyRxState *s)
{
    uint32_t cmn = s->regs[DPHY_CMN_SSM / 4];
    uint32_t lane = s->regs[DPHY_WRAP_LANE / 4];

    /*
     * The model's reading of TRM 12.7.2.3.1.2-3 and sheet 099's wrapper
     * LANE: the common start-up state machine and the RX mode both
     * enabled, the common out of reset (LANE_RSTB_CMN "0: asserted 1:
     * released"; TI's Linux releases it on J784S4 before it waits for the
     * lanes, cdns-dphy-rx.c:158-162) and powered (PSO_CMN "1: CMN is
     * power OFF"); then the common and the lanes come ready at once (no
     * PLL or band-gap delay).
     */
    /* HW-VERIFY(csi): DPHY_RX is ready at once when CMN0_CMN_DIG_TBIT2 O_CMN_SSM_EN (bit 0) and O_CMN_RX_MODE_EN (bit 10) are both set, LANE_RSTB_CMN (bit 23 of 0x04581000) is set and PSO_CMN (bit 24) is clear: wrapper LANE CMN_READY (bit 30 of 0x04581000) reads 1 and the lane control registers at +C10h, C14h, C20h, C30h and C3Ch read bit 0 (lane ready) = 1, with no start-up delay, with no clock from a sensor; TI: TRM 12.7.2.3.1.2-3 give the start-up order and sheet 98 the fields (CMN_READY "completion of the startup process of the common module", LANE_RSTB_CMN "SW reset for CMN. 0:asserted 1:released", PSO_CMN "1 : CMN is power OFF"); the registers at C10h-C3Ch are in no TI document (bit 0 from TI Linux cdns-dphy-rx.c:42-48); the delays and the dependence on a sensor clock are not said; check: with DPHY_RX0 powered and no sensor attached, set bits 0 and 10 of 0x04580020 while 0x04581000 is 0 and read 0x04581000 and 0x04580C10 at once; repeat with 0x04581000 = 00800000h and with 01800000h: bit 30 and bit 0 set at the first read with 00800000h only (not with 0 nor 01800000h) means the model is right (the independent test's reading); a lane ready that needs the sensor's clock means the no-sensor answer is wrong */
    return (cmn & DPHY_CMN_SSM_EN) && (cmn & DPHY_CMN_RX_MODE_EN) &&
           (lane & DPHY_WRAP_LANE_RSTB_CMN) && !(lane & DPHY_WRAP_PSO_CMN);
}

/*
 * A lane's own reset and enable (TRM 12.7.2.3.1.2.1, Figure 12-537: each
 * lane is configured, then released from reset, and comes ready once the
 * common is ready).  The DPHY_RX has no lane reset register of its own
 * (sheet 099); the PPI's lane enables and resets come from the CSI_RX_IF's
 * DPHY_LANE_CONTROL (sheet 075: DLn/CL_ENABLE bits 0-4, DLn/CL_RESET bits
 * 12-16; cdns-csi2rx.c:400-406 sets both before it starts the PHY).
 * @b is the lane in that layout: 0-3 data lanes 0-3, 4 the clock lane.
 * Without a linked CSI_RX_IF the lanes follow the common alone.
 */
/* HW-VERIFY(csi): a DPHY_RXn lane is ready (its ISO lane control register at +C10h clock, C14h/C20h/C30h/C3Ch data lanes 0-3, bit 0 = 1) only while the common is ready and the lane is enabled and out of reset in CSI_RX_IFn DPHY_LANE_CONTROL (CL_ENABLE + CL_RESET bits 4 and 16, DLk_ENABLE + DLk_RESET bits k and 12 + k; a RESET bit of 1 releases the lane, as Linux runs the lanes with both set), at once; a lane enabled and released before the common comes ready when the common does; TI: TRM 12.7.2.3.1.2.1 and Figure 12-537 say each lane comes ready after its own reset release once the common is ready, sheet 74 names the DPHY_LANE_CONTROL bits "DPHY ... Reset"/"Enable" without polarity or a link to the PHY's lane resets, and the ISO registers are in no TI document; check: on an EVM with DPHY_RX2 started as cdns-dphy-rx.c does (0x045A0020 = 0x429, 0x045A1000 = 0x00800000) and CSI_RX_IF2 powered, write 0x04524040 = 0 and read 0x045A0C10 and 0x045A0C14: bit 0 clear means the model is right; then write 0x04524040 = 0x00011011 (clock lane and data lane 0) and read 0x045A0C10, C14 (1) and C20 (0) */
static bool dphy_lane_up(TIJ784S4DphyRxState *s, int b)
{
    uint32_t need = BIT(b) | BIT(12 + b);

    return !s->csi ||
           (s->csi->regs[CSIRX_DPHY_LANE_CONTROL / 4] & need) == need;
}

static bool dphy_lane_ready(TIJ784S4DphyRxState *s, int b)
{
    return dphy_ready(s) && dphy_lane_up(s, b);
}

/*
 * Escape-mode ULPS (TRM 12.7.2.1.1: forward escape mode on the data
 * lanes, ULPS entry and exit; each data lane HS or ULP on its own; the
 * clock lane's ULPS).  The transmitter's line state is the model's
 * property "ulps-lanes"; a lane reports ULPS over the PPI (CSI_RX_IF
 * DPHY_STATUS) only while it is ready.  LPDT and triggers, the other
 * escape-mode functions, have no PPI signal that reaches a register
 * (sheet 075 DPHY_STATUS shows only stop state and ULPS).
 */
/* HW-VERIFY(csi): a ready lane the sensor holds in ULPS reads StopState 0, ULPSActiveNot 0 and RxULPSEsc 1 (clock lane: StopState 0, ULPSActiveNot 0, RxULPSClkNot 0) in CSI_RX_IF DPHY_STATUS, and back in stop state (StopState 1, ULPSActiveNot 1, RxULPSEsc 0 / RxULPSClkNot 1) at once when the sensor leaves ULPS (no Mark-1 wake-up time of 1 ms), each lane on its own; a used lane or the clock lane in ULPS stops packet reception; TI: TRM 12.7.2.1.1 lists ULPS entry and exit per data lane and sheet 74 names the DPHY_STATUS bits, not their values in ULPS nor the wake-up timing (those are MIPI D-PHY's PPI: RxUlpsEsc high, UlpsActiveNot low, Stopstate low); check: on an EVM with a CSI-2 sensor on CSI_RX_IF2 (TI's OV5640 overlay, 2 lanes) put into a standby that takes its lanes to ULPS (MIPI D-PHY escape entry), read 0x04524048 with the lanes enabled and out of reset before and during the standby: 00003307h (clock and data lanes 0-1 in stop state) before, then bits 10 and 14 set and bits 0-2, 8-9 and 12-13 clear means the model is right; then leave the standby and read again */
static bool dphy_lane_ulps(TIJ784S4DphyRxState *s, int b)
{
    return (s->ulps_lanes & BIT(b)) && dphy_lane_ready(s, b);
}

/*
 * The PMA "TBIT" test registers that sheet 099 does not list but TRM
 * 12.7.2.3.1.5-7 names (DPHY_RX_VBUS2APB_CMN0_CMN_DIG_TBITn,
 * CLK0_RX_DIG_TBITn, DL0-3_RX_DIG_TBITn, PCS_TX_DIG_TBITn;
 * TRM 12.7.2.3.1).  No TI document gives
 * their offsets one by one; the layout is TI's own, read off the two
 * D-PHY sheets: CMN0_CMN_DIG_TBITn at 0x18 + 4n (sheet 099 and the
 * DPHY_TX sheet 100 both put TBIT2/10/13/14 at 0x20/0x40/0x4c/0x50),
 * PCS_TX_DIG_TBITn at 0xb00 + 4n (sheet 099: TBIT0-3 at 0xb00-0xb0c),
 * and the lanes as sheet 100 has them for the TX PHY: CLK0 at 0x100,
 * DLk at 0x200 + 0x100k, TBITn at +0x1c + 4n (CLK0_TX_DIG_TBIT14 0x154,
 * DL0-3_TX_DIG_TBIT20 0x26c-0x56c).  That the RX PHY's lanes sit where
 * the TX PHY's do is the model's reading, from the CMN and PCS offsets
 * the two sheets share.  Each is a named stub: reset 0 (no reset value
 * in TI's documents), stored, every access logged under -d unimp with
 * TI's name.  The lanes have a window each ("dphy-rx-clk0-rx-dig",
 * "dphy-rx-dl<k>-rx-dig"); the CMN0 and PCS ones share the sheet's
 * window.  The few the TRM's test procedures poll or read back are
 * modelled below (dphy_lp_override(), dphy_bist_complete()).
 */
#define DPHY_PMA_CMN_TBIT0      0x18
/* HW-VERIFY(csi): the DPHY_RX lane test registers sit where the DPHY_TX sheet puts the TX lanes' ones: CLK0_RX_DIG_TBITn at 0x04580100 + 1Ch + 4n and DLk_RX_DIG_TBITn at 0x04580200 + 100h*k + 1Ch + 4n (DPHY_RX0), all reset 0; TI: TRM 12.7.2.3.1.5-7 names these registers without offsets and workbook sheet 98 (DPHY_RX0) does not list them; the DPHY_TX sheet gives the TX lane layout, and the CMN and PCS TBIT offsets are the same in both sheets; check: on a powered DPHY_RX0 read 0x0458021C (DL0_RX_DIG_TBIT0 by this layout), write a test value and read it back, then run the TRM 12.7.2.3.1.5 procedure with these addresses: a value that sticks and a procedure that has the effect the TRM describes supports the layout; a bus error or a register that never changes means the offsets differ */
#define DPHY_PMA_LANE_BASE      0x100
#define DPHY_PMA_LANE_TBIT0     0x1c
#define DPHY_PCS_TBIT0          0xb00
#define DPHY_PCS_END            0xb40

static const char *const dphy_lane_name[TI_DPHY_RX_NUM_LANE_WINDOWS] = {
    "CLK0", "DL0", "DL1", "DL2", "DL3",
};

/* TI's name of a CMN0 or PCS test register at @off, or false. */
static bool dphy_tbit_name(hwaddr off, char *buf, size_t n)
{
    if (off >= DPHY_PMA_CMN_TBIT0 && off < DPHY_PMA_LANE_BASE) {
        snprintf(buf, n, "DPHY_RX_VBUS2APB_CMN0_CMN_DIG_TBIT%u",
                 (unsigned)(off - DPHY_PMA_CMN_TBIT0) / 4);
        return true;
    }
    if (off >= DPHY_PCS_TBIT0 && off < DPHY_PCS_END) {
        snprintf(buf, n, "DPHY_RX_VBUS2APB_PCS_TX_DIG_TBIT%u",
                 (unsigned)(off - DPHY_PCS_TBIT0) / 4);
        return true;
    }
    return false;
}

/*
 * The digital side of the TRM's PMA test procedures (12.7.2.3.1.5 clock
 * lane LP receiver test, 12.7.2.3.1.6 data lane LP receiver test,
 * 12.7.2.3.1.7 HS receiver BIST): what software polls and reads back.
 * The analog receivers, the pattern generator's line and the checkers'
 * sampling are not modelled: a loop-back that TI's procedure expects to
 * pass passes at once, with no timing.
 *
 *  - ISO_PHY_ISO_CMN_CTRL O_CMN_READY (bit 5) and LANE_READY_CMN (bit 8)
 *    follow dphy_ready() (the common and its lanes come ready together).
 *  - CMN0_CMN_DIG_TBIT56 I_CMN_RX_SSM_STATE (bits 20:11) reads TI's
 *    "done" value 100000000b once ready, 0 before.
 *  - LP override: CMN0_CMN_DIG_TBIT28 bits 23/21 (clock lanes) and 19/17
 *    (data lanes) enable the override, bits 22/20 and 18/16 carry the LP
 *    value; with the BIST island on (CMN0_CMN_DIG_TBIT21 bit 0), the lane
 *    out of reset and the lane's LP override mux on (clock lane:
 *    RX_DIG_TBIT2 bit 24, data lane k: DLk_RX_DIG_TBIT30 bit 1), the
 *    value reads back in the lane's LP receiver field (CLK0_RX_DIG_TBIT4
 *    / DLk_RX_DIG_TBIT34 bits 13:12) and, with the lane's ULPS receiver
 *    forced on (clock lane RX_DIG_TBIT2 bits 1:0 = 11b, data lane
 *    DLk_RX_DIG_TBIT1 bits 9:8 = 11b), in its ULPS receiver field (bits
 *    9:8, else 0).
 *  - BIST: CMN0_CMN_DIG_TBIT22 bit 0 0->1 with the island on and the PHY
 *    ready runs the default pattern; it completes at once unless
 *    CMN0_CMN_DIG_TBIT24 BIST_INF_MODE (bit 15) is set, then when that
 *    bit is cleared.  Completion sets CMN0_CMN_DIG_TBIT50 BIST_COMPLETE
 *    (bit 1) and, in each data lane whose checker is on
 *    (DLk_RX_DIG_TBIT27 bit 0), DLk_RX_DIG_TBIT48 W_DRX_BIST_PASS (0) and
 *    R_PAT_CHE_SYNC (1) with W_BIST_ERROR (2) 0 and DLk_RX_DIG_TBIT47 =
 *    15 packets, 0 errors when the lane's HS override muxes are on
 *    (DLk_RX_DIG_TBIT2 bits 21:20 = 11b and DLk_RX_DIG_TBIT30 bit 0),
 *    else no sync, no pass and 0 packets.  Toggling DLk_RX_DIG_TBIT29
 *    TM_CLEAR_BIST (bit 28) clears that lane's TBIT47/48 results;
 *    writing CMN0_CMN_DIG_TBIT24 BIST_CLEAR (bit 6) = 1 clears
 *    BIST_COMPLETE.  BIST_COMPLETE is read-only; the lanes' result
 *    registers keep what software writes until the next result.
 */
#define DPHY_ISO_CMN_CTRL           0x0c00
#define   DPHY_ISO_O_CMN_READY      BIT(5)
#define   DPHY_ISO_LANE_READY_CMN   BIT(8)
#define DPHY_CMN_TBIT(n)            (DPHY_PMA_CMN_TBIT0 + 4 * (n))
/* @l: 0 = CLK0, 1 + k = DLk */
#define DPHY_LANE_TBIT(l, n)        (DPHY_PMA_LANE_BASE * ((l) + 1) + \
                                     DPHY_PMA_LANE_TBIT0 + 4 * (n))
#define DPHY_CMN_BIST_ISLAND        BIT(0)      /* TBIT21 O_RX_DIG_BIST_EN */
#define DPHY_CMN_BIST_GEN_EN        BIT(0)      /* TBIT22 TM_BIST_EN */
#define DPHY_CMN_BIST_INF_MODE      BIT(15)     /* TBIT24 */
#define DPHY_CMN_BIST_CLEAR         BIT(6)      /* TBIT24 */
#define DPHY_CMN_BIST_COMPLETE      BIT(1)      /* TBIT50 */
#define DPHY_CMN_SSM_STATE_MASK     MAKE_64BIT_MASK(11, 10)  /* TBIT56 */
#define DPHY_CMN_SSM_STATE_DONE     (0x100u << 11)
#define DPHY_LANE_LP_MUX_CL         BIT(24)     /* RX_DIG_TBIT2 */
#define DPHY_LANE_HS_MUX            (BIT(21) | BIT(20))  /* RX_DIG_TBIT2 */
#define DPHY_LANE_ULPS_CL           (BIT(1) | BIT(0))    /* RX_DIG_TBIT2 */
#define DPHY_LANE_ULPS_DL           (BIT(9) | BIT(8))    /* DL TBIT1 */
#define DPHY_LANE_LP_MUX_DL         BIT(1)      /* DL TBIT30 */
#define DPHY_LANE_HS_MUX_DL         BIT(0)      /* DL TBIT30 */
#define DPHY_LANE_CHK_EN            BIT(0)      /* DL TBIT27 */
#define DPHY_LANE_CLEAR_BIST        BIT(28)     /* DL TBIT29 */
#define DPHY_LANE_BIST_RESULT       (BIT(2) | BIT(1) | BIT(0))  /* TBIT48 */
#define DPHY_LANE_BIST_PASS_SYNC    (BIT(1) | BIT(0))
#define DPHY_BIST_DEFAULT_PKTS      15
#define DPHY_LANE_LP_FIELDS         0x3300u     /* bits 13:12 and 9:8 */

static uint32_t *dphy_reg(TIJ784S4DphyRxState *s, hwaddr off)
{
    return &s->regs[off / 4];
}

/*
 * The LP override's value for lane @l (0 = CLK0, 1 + k = DLk), or -1 when
 * the override does not reach the lane; *ulp says whether the lane's ULPS
 * receiver is forced on.
 */
static int dphy_lp_override(TIJ784S4DphyRxState *s, int l, bool *ulp)
{
    uint32_t t28 = *dphy_reg(s, DPHY_CMN_TBIT(28));
    int sh = l ? 16 : 20;   /* data lanes 19:16, clock lanes 23:20 */

    /* HW-VERIFY(csi): the LP override of TRM 12.7.2.3.1.5-6 reaches a lane when CMN0_CMN_DIG_TBIT21 bit 0, CMN0_CMN_DIG_TBIT28 bits 23 and 21 (clock lanes) or 19 and 17 (data lanes) and the lane's LP mux (clock lane: CLK0 or DL0 RX_DIG_TBIT2 bit 24; data lane k: DLk_RX_DIG_TBIT30 bit 1) are set and the PHY is ready; then the 2-bit value {TBIT28 bit 22, bit 20} (data lanes {18, 16}) reads back in CLK0_RX_DIG_TBIT4 / DLk_RX_DIG_TBIT34 bits 13:12, and in bits 9:8 when the ULPS receiver is forced on (else 0), at once; TI: the procedures give only the steps and the expected read-back (value written to "TBIT28[22,20]" read in bits 13:12 and 9:8), not which TBIT28 bits are enables, which bit carries which half of the value, the clock lane's mux register (TI names DL0_RX_DIG_TBIT2 for the clock lanes), or what the fields read with the override off; check: on a powered DPHY_RX0 with nothing attached run TRM 12.7.2.3.1.5 with the model's offsets (hw/misc/ti-j784s4-csi2.c), writing 0x00D00000/0x00A00000 (values 01b/10b) to 0x04580088 and reading 0x0458012C: 0x00001100/0x00002200 means the model is right; then the same without the mux bit (0x04580124 bit 24 clear) */
    if (!(*dphy_reg(s, DPHY_CMN_TBIT(21)) & DPHY_CMN_BIST_ISLAND) ||
        !dphy_ready(s) ||
        ((t28 >> sh) & 0xa) != 0xa) {
        return -1;
    }
    if (l == 0) {
        uint32_t c2 = *dphy_reg(s, DPHY_LANE_TBIT(0, 2));
        uint32_t d2 = *dphy_reg(s, DPHY_LANE_TBIT(1, 2));

        if (!((c2 | d2) & DPHY_LANE_LP_MUX_CL)) {
            return -1;
        }
        *ulp = (c2 & DPHY_LANE_ULPS_CL) == DPHY_LANE_ULPS_CL ||
               (d2 & DPHY_LANE_ULPS_CL) == DPHY_LANE_ULPS_CL;
    } else {
        if (!(*dphy_reg(s, DPHY_LANE_TBIT(l, 30)) & DPHY_LANE_LP_MUX_DL)) {
            return -1;
        }
        *ulp = (*dphy_reg(s, DPHY_LANE_TBIT(l, 1)) & DPHY_LANE_ULPS_DL) ==
               DPHY_LANE_ULPS_DL;
    }
    return (((t28 >> sh) & 4) >> 1) | ((t28 >> sh) & 1);
}

/* The default pattern has been generated: latch every checker's result. */
static void dphy_bist_complete(TIJ784S4DphyRxState *s)
{
    *dphy_reg(s, DPHY_CMN_TBIT(50)) |= DPHY_CMN_BIST_COMPLETE;
    for (int l = 1; l < TI_DPHY_RX_NUM_LANE_WINDOWS; l++) {
        uint32_t *res = dphy_reg(s, DPHY_LANE_TBIT(l, 48));
        uint32_t *cnt = dphy_reg(s, DPHY_LANE_TBIT(l, 47));
        bool hs = (*dphy_reg(s, DPHY_LANE_TBIT(l, 2)) & DPHY_LANE_HS_MUX) ==
                  DPHY_LANE_HS_MUX &&
                  (*dphy_reg(s, DPHY_LANE_TBIT(l, 30)) & DPHY_LANE_HS_MUX_DL);

        if (!(*dphy_reg(s, DPHY_LANE_TBIT(l, 27)) & DPHY_LANE_CHK_EN)) {
            continue;
        }
        *res &= ~DPHY_LANE_BIST_RESULT;
        if (hs) {
            *res |= DPHY_LANE_BIST_PASS_SYNC;
            *cnt = DPHY_BIST_DEFAULT_PKTS;      /* 0 errors in 31:16 */
        } else {
            *cnt = 0;
        }
    }
}

static bool dphy_bist_can_run(TIJ784S4DphyRxState *s)
{
    return (*dphy_reg(s, DPHY_CMN_TBIT(21)) & DPHY_CMN_BIST_ISLAND) &&
           dphy_ready(s);
}

/* A write of @val to CMN0_CMN_DIG_TBITn at @off, the old value @old. */
static void dphy_cmn_tbit_write(TIJ784S4DphyRxState *s, hwaddr off,
                                uint32_t old, uint32_t val)
{
    /* HW-VERIFY(csi): the RX HS BIST completes at once: CMN0_CMN_DIG_TBIT22 bit 0 0->1 with CMN0_CMN_DIG_TBIT21 bit 0 set and the PHY ready sets CMN0_CMN_DIG_TBIT50 BIST_COMPLETE (bit 1, read-only) at the next read (with BIST_INF_MODE set: when TBIT24 bit 15 goes 1->0), and every data lane with its checker on (DLk_RX_DIG_TBIT27 bit 0) and its HS muxes on (DLk_RX_DIG_TBIT2 bits 21:20, DLk_RX_DIG_TBIT30 bit 0) reads DLk_RX_DIG_TBIT48 bits 2:0 = 011b and DLk_RX_DIG_TBIT47 = 0000000Fh (15 packets, also after an infinite run); TI: TRM 12.7.2.3.1.7.2 says complete comes at least 100 ns after the start, 15 packets "by default", pass/sync/no error for a good PHY; it does not say what an infinite run counts, whether BIST_COMPLETE or the lane results are writable, or how long the generator runs; check: on a powered DPHY_RX0 with nothing attached run TRM 12.7.2.3.1.7 with the model's offsets (0x04580070 TBIT22, 0x045800E0 TBIT50, DL0 TBIT47/48 at 0x045802D8/0x045802DC): BIST_COMPLETE 1 within 1 us and 0x0000000F/0x3 in DL0 means the model is right; also write 2 to 0x045800E0 before the run (the model keeps 0) */
    switch ((off - DPHY_PMA_CMN_TBIT0) / 4) {
    case 22:
        if (!(old & DPHY_CMN_BIST_GEN_EN) && (val & DPHY_CMN_BIST_GEN_EN) &&
            dphy_bist_can_run(s) &&
            !(*dphy_reg(s, DPHY_CMN_TBIT(24)) & DPHY_CMN_BIST_INF_MODE)) {
            dphy_bist_complete(s);
        }
        break;
    case 24:
        if (val & DPHY_CMN_BIST_CLEAR) {
            *dphy_reg(s, DPHY_CMN_TBIT(50)) &= ~DPHY_CMN_BIST_COMPLETE;
        } else if ((old & DPHY_CMN_BIST_INF_MODE) &&
                   !(val & DPHY_CMN_BIST_INF_MODE) &&
                   (*dphy_reg(s, DPHY_CMN_TBIT(22)) & DPHY_CMN_BIST_GEN_EN) &&
                   dphy_bist_can_run(s) &&
                   !(*dphy_reg(s, DPHY_CMN_TBIT(50)) &
                     DPHY_CMN_BIST_COMPLETE)) {
            dphy_bist_complete(s);
        }
        break;
    case 50:
        *dphy_reg(s, off) = (val & ~DPHY_CMN_BIST_COMPLETE) |
                            (old & DPHY_CMN_BIST_COMPLETE);
        break;
    }
}

/* The value a read of CMN0_CMN_DIG_TBITn at @off returns. */
static uint32_t dphy_cmn_tbit_read(TIJ784S4DphyRxState *s, hwaddr off)
{
    uint32_t v = *dphy_reg(s, off);

    if (off == DPHY_CMN_TBIT(56)) {
        /* HW-VERIFY(csi): CMN0_CMN_DIG_TBIT56 I_CMN_RX_SSM_STATE (bits 20:11, read-only) reads 100000000b (bit 19 set, 00080000h) as soon as the PHY is ready (wrapper LANE CMN_READY) and 0 before; TI: TRM 12.7.2.3.1.5.2 step 5 says to poll the 10-bit field "until it is set to 9'b100000000" (a 9-bit value) and names no other state or timing; check: on a powered DPHY_RX0 read 0x045800F8 before and after the TRM 12.7.2.3.1.2 start-up: 0 then 00080000h (other bits aside) means the model is right */
        v = (v & ~DPHY_CMN_SSM_STATE_MASK) |
            (dphy_ready(s) ? DPHY_CMN_SSM_STATE_DONE : 0);
    }
    return v;
}

static uint64_t dphy_lane_read(void *opaque, hwaddr off, unsigned size)
{
    TIDphyRxWindow *w = opaque;
    hwaddr a = DPHY_PMA_LANE_BASE * (w->lane + 1) + off;
    uint32_t v = w->s->regs[a / 4];

    if ((w->lane == 0 && a == DPHY_LANE_TBIT(0, 4)) ||
        (w->lane > 0 && a == DPHY_LANE_TBIT(w->lane, 34))) {
        bool ulp = false;
        int lp = dphy_lp_override(w->s, w->lane, &ulp);

        if (lp >= 0) {
            v = (v & ~DPHY_LANE_LP_FIELDS) | (lp << 12) | (ulp ? lp << 8 : 0);
        }
    }
    if (off >= DPHY_PMA_LANE_TBIT0) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: read DPHY_RX_VBUS2APB_"
                      "%s_RX_DIG_TBIT%u (0x%03" HWADDR_PRIx ") = 0x%x: "
                      "stored value; analog PMA test function not modelled\n",
                      dphy_lane_name[w->lane],
                      (unsigned)(off - DPHY_PMA_LANE_TBIT0) / 4, a, v);
    } else {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: read of 0x%03"
                      HWADDR_PRIx " (%s lane, below TBIT0): no TI name\n",
                      a, dphy_lane_name[w->lane]);
    }
    return v;
}

static void dphy_lane_write(void *opaque, hwaddr off, uint64_t val,
                            unsigned size)
{
    TIDphyRxWindow *w = opaque;
    hwaddr a = DPHY_PMA_LANE_BASE * (w->lane + 1) + off;
    uint32_t old = w->s->regs[a / 4];

    w->s->regs[a / 4] = val;
    if (w->lane > 0 && a == DPHY_LANE_TBIT(w->lane, 29) &&
        ((old ^ val) & DPHY_LANE_CLEAR_BIST)) {
        /* TRM 12.7.2.3.1.7.2 step 14: a toggle clears the checker */
        *dphy_reg(w->s, DPHY_LANE_TBIT(w->lane, 47)) = 0;
        *dphy_reg(w->s, DPHY_LANE_TBIT(w->lane, 48)) &=
            ~DPHY_LANE_BIST_RESULT;
    }
    qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: DPHY_RX_VBUS2APB_%s_RX_DIG_"
                  "TBIT%u (0x%03" HWADDR_PRIx ") = 0x%" PRIx64 ": stored; "
                  "analog PMA test function not modelled\n",
                  dphy_lane_name[w->lane],
                  off >= DPHY_PMA_LANE_TBIT0 ?
                  (unsigned)(off - DPHY_PMA_LANE_TBIT0) / 4 : 0, a, val);
}

static const MemoryRegionOps dphy_lane_ops = {
    .read = dphy_lane_read,
    .write = dphy_lane_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/*
 * Clock lane HS clock (TRM 12.7.2.1.1: the clock lane receives the HS
 * clock; sheet 099 wrapper LANE RXCLKACTIVEHSCLK).  The model's sensor is
 * the CSI_RX_IF's frame source: it drives the HS clock while it sends,
 * i.e. while a stream of the linked CSI_RX_IF runs over an up link with
 * this PHY ready.
 */
/* HW-VERIFY(csi): wrapper LANE RXCLKACTIVEHSCLK (bit 31 of 0x04581000 + n * 0x10000) reads 1 while the DPHY_RX is ready and its CSI_RX_IF receives (a stream running, clock and used data lanes enabled and out of reset, the test pattern on) and 0 otherwise; TI: sheet 98 names the bit (RXCLKACTIVEHSCLK, R) and TRM 12.7.2.1.1 says the clock lane receives the HS clock; that a sensor's continuous clock keeps it 1 between streams is not said; check: on an EVM with TI's OV5640 overlay on CSI_RX_IF2, read 0x045A1000 before streaming, while streaming (yavta) and after: bit 31 set only while streaming means the model is right; set before START means the sensor's clock runs on its own */
static bool dphy_hs_clock(TIJ784S4DphyRxState *s)
{
    TIJ784S4Csi2RxState *c = s->csi;

    return c && c->test_pattern && dphy_ready(s) &&
           csi2rx_any_running(c) && csi2rx_link_up(c);
}

static uint64_t dphy_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DphyRxState *s = opaque;
    const TIJ784S4CsiReg *r;

    if (off >= DPHY_ISO_BASE && off < DPHY_ISO_END) {
        uint32_t v = s->regs[off / 4];
        int b = dphy_iso_lane(off);

        if (b >= 0) {
            v &= ~DPHY_ISO_LANE_READY;
            v |= dphy_lane_ready(s, b) ? DPHY_ISO_LANE_READY : 0;
        } else if (off == DPHY_ISO_CMN_CTRL) {
            /* HW-VERIFY(csi): ISO_PHY_ISO_CMN_CTRL is the first ISO register, +C00h, and its O_CMN_READY (bit 5) and LANE_READY_CMN (bit 8) are read-only and both follow the model's ready (wrapper LANE CMN_READY); TI: TRM 12.7.2.3.1.5.2-12.7.2.3.1.7.2 name DPHY_RX_VBUS2APB_ISO_PHY_ISO_CMN_CTRL bits 5 and 8 with no offset, no workbook sheet lists the ISO block, TI Linux cdns-dphy-rx.c:42-46 starts the lane registers at +C10h; the SERDES (sheet 250) has its PHY_ISO_CMN_CTRL first in its PCS common block; check: on a powered DPHY_RX0 read 0x04580C00 before and after the TRM 12.7.2.3.1.2 start-up (0x04580020 bits 0 and 10, 0x04581000 bit 23): bits 5 and 8 going 0 -> 1 means the model is right; if they stay 0 read 0x04580C04-0x04580C0C the same way */
            v &= ~(DPHY_ISO_O_CMN_READY | DPHY_ISO_LANE_READY_CMN);
            v |= dphy_ready(s) ?
                 DPHY_ISO_O_CMN_READY | DPHY_ISO_LANE_READY_CMN : 0;
        }
        return v;
    }
    r = csi_find(ti_dphy_rx_regs, ARRAY_SIZE(ti_dphy_rx_regs), off);
    if (!r) {
        char name[48];

        if (dphy_tbit_name(off, name, sizeof(name))) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: read %s (0x%03"
                          HWADDR_PRIx ") = 0x%x: stored value; PMA test "
                          "function: digital read-back only\n", name, off,
                          s->regs[off / 4]);
            return off < DPHY_PMA_LANE_BASE ? dphy_cmn_tbit_read(s, off) :
                                              s->regs[off / 4];
        }
        qemu_log_mask(LOG_UNIMP, "%s: read of unknown offset 0x%" HWADDR_PRIx
                      "\n", __func__, off);
        return 0;
    }
    if (off == DPHY_WRAP_LANE) {
        return (s->regs[off / 4] &
                ~(DPHY_WRAP_CMN_READY | DPHY_WRAP_RXCLKACTIVEHSCLK)) |
               (dphy_ready(s) ? DPHY_WRAP_CMN_READY : 0) |
               (dphy_hs_clock(s) ? DPHY_WRAP_RXCLKACTIVEHSCLK : 0);
    }
    return s->regs[off / 4] & ~r->wo;
}

static void dphy_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4DphyRxState *s = opaque;
    const TIJ784S4CsiReg *r;

    if (off >= DPHY_ISO_BASE && off < DPHY_ISO_END) {
        s->regs[off / 4] = val;
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: ISO register 0x%"
                      HWADDR_PRIx " = 0x%" PRIx64 ": stored, its function "
                      "not modelled\n", off, val);
        return;
    }
    r = csi_find(ti_dphy_rx_regs, ARRAY_SIZE(ti_dphy_rx_regs), off);
    if (!r) {
        char name[48];

        if (dphy_tbit_name(off, name, sizeof(name))) {
            uint32_t old = s->regs[off / 4];

            s->regs[off / 4] = val;
            if (off < DPHY_PMA_LANE_BASE) {
                dphy_cmn_tbit_write(s, off, old, val);
            }
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: %s (0x%03"
                          HWADDR_PRIx ") = 0x%" PRIx64 ": stored; PMA test "
                          "function not modelled\n", name, off, val);
            return;
        }
        qemu_log_mask(LOG_UNIMP, "%s: write of unknown offset 0x%"
                      HWADDR_PRIx " value 0x%" PRIx64 "\n", __func__, off,
                      val);
        return;
    }
    s->regs[off / 4] = csi_apply(r, s->regs[off / 4], val);
    /*
     * Lane ready follows the registers (dphy_ready()); the analog PHY
     * (bandgap, PLL, lane calibration, HS/LP reception) is not modelled.
     */
    qemu_log_mask(LOG_UNIMP, "ti-j784s4-dphy-rx: %s (0x%" HWADDR_PRIx
                  ") = 0x%" PRIx64 ": stored; analog PHY function not "
                  "modelled\n", r->name, off, val);
}

static const MemoryRegionOps dphy_ops = {
    .read = dphy_read,
    .write = dphy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void dphy_reset(DeviceState *dev)
{
    TIJ784S4DphyRxState *s = TI_J784S4_DPHY_RX(dev);

    memset(s->regs, 0, sizeof(s->regs));
    csi_reset_regs(s->regs, ti_dphy_rx_regs, ARRAY_SIZE(ti_dphy_rx_regs));
}

static void dphy_init(Object *obj)
{
    TIJ784S4DphyRxState *s = TI_J784S4_DPHY_RX(obj);

    memory_region_init_io(&s->iomem, obj, &dphy_ops, s,
                          TYPE_TI_J784S4_DPHY_RX, TI_DPHY_RX_MMIO_SIZE);
    for (int i = 0; i < TI_DPHY_RX_NUM_LANE_WINDOWS; i++) {
        g_autofree char *up = g_strdup_printf("dphy-rx-%s-rx-dig",
                                              dphy_lane_name[i]);
        g_autofree char *name = g_ascii_strdown(up, -1);

        s->lane_win[i].s = s;
        s->lane_win[i].lane = i;
        memory_region_init_io(&s->lane_win[i].mr, obj, &dphy_lane_ops,
                              &s->lane_win[i], name, DPHY_PMA_LANE_BASE);
        memory_region_add_subregion_overlap(&s->iomem,
                                            DPHY_PMA_LANE_BASE * (i + 1),
                                            &s->lane_win[i].mr, 1);
    }
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    /* back link to the CSI_RX_IF it feeds (no reference: the SoC owns both) */
    object_property_add_link(obj, "csi", TYPE_TI_J784S4_CSI2RX,
                             (Object **)&s->csi,
                             qdev_prop_allow_set_link_before_realize, 0);
    /* the sensor's ULPS lanes (dphy_lane_ulps()), settable at run time */
    object_property_add_uint32_ptr(obj, "ulps-lanes", &s->ulps_lanes,
                                   OBJ_PROP_FLAG_READWRITE);
}

static const VMStateDescription vmstate_dphy = {
    .name = TYPE_TI_J784S4_DPHY_RX,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIJ784S4DphyRxState, TI_DPHY_RX_REG_WORDS),
        VMSTATE_UINT32(ulps_lanes, TIJ784S4DphyRxState),
        VMSTATE_END_OF_LIST()
    }
};

static void dphy_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, dphy_reset);
    dc->vmsd = &vmstate_dphy;
    dc->desc = "TI J784S4 DPHY_RX (Cadence D-PHY RX)";
}

static const TypeInfo csi2_types[] = {
    {
        .name = TYPE_TI_J784S4_CSI2RX,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4Csi2RxState),
        .instance_init = csi2rx_init,
        .class_init = csi2rx_class_init,
    }, {
        .name = TYPE_TI_J784S4_DPHY_RX,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4DphyRxState),
        .instance_init = dphy_init,
        .class_init = dphy_class_init,
    },
};

DEFINE_TYPES(csi2_types)
