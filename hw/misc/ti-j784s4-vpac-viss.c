/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI J784S4 VPAC: the VISS0 sub-block (Vision Imaging Subsystem, TRM
 * SPRUJ52E 6.7.3), window +0x100000 to +0x1FFFFF of each VPAC (VPAC0
 * 0x03900000, VPAC1 0x03D00000).
 *
 * The registers themselves are the VPAC model's register file
 * (ti-j784s4-vpac.c, sheet 248_VPAC0 rows); this file is a 1 MiB region
 * laid over that window which adds TI's VISS behaviour around it:
 * - Accesses of 1, 2, 4 and 8 bytes; a write narrower than 32 bits sets
 *   VISS_DBG_STAT.PRTL_WR when VISS_DBG_CTL.PRTL_WR_EN is set (sheet 248
 *   VISS_DBG_CTL / VISS_DBG_STAT) and writes only its bytes.
 * - GLBCE bypass (TRM 6.7.3.1.8.4.2): with VISS_CNTL.GLBCE_EN clear an
 *   access to the GLBCE registers or statistics memory gets an error
 *   response and raises INTD event VISS0_GLBCE_CFG_ERR.
 * - Configuration errors (TRM 6.7.3.1.12, Table 6-133, sheet 248 *_INT_STAT
 *   rows): an access to a VISS LUT, line or statistics memory, or a write
 *   to a non-shadowed register, while a VISS frame is active sets the
 *   sub-block's status bit (RAWFE_INT_STAT, GLBCE_INT_STAT, NSF4V_INT_STAT,
 *   FLEXCFA_INT_STATUS, FLEXCC_INT_STATUS, FLEXEE_INT_STATUS, CAC_INT_STAT
 *   of FCP and FCP2) and its merged INTD event (group 0).  An incomplete
 *   histogram read (FCC HIST, NSF4V RAWHIST) is reported at the next frame.
 *   The raw histogram and its LUT go with NSF4VCORE_HIST_CTRL HIST_EN /
 *   LUT_EN, not with VISS_CNTL.NSF4V_EN (TRM 6.7.3.1.8.3, Figure 6-57).
 * - Raw histogram banks (sheet 248 NSF4VCORE_HIST_CTRL.BANK): two banks of
 *   128 HIST_j words; the RAWHIST window shows the one the datapath does
 *   not have, a BANK change takes effect at once outside a VISS frame and
 *   at the frame's end inside one, and the datapath's bank is initialised
 *   at each frame start with HIST_EN (TRM 6.7.3.1.8.3).  No pixels are
 *   counted: the histogram itself is image processing (vision ruling).
 * - A VISS frame (HTS HWA0 pipeline, ti-j784s4-vpac.c): H3A_PCR BUSYAF /
 *   BUSYAEAWB from start to end and the AEW, AF and H3A events at the end;
 *   OVF and the H3A buffer overflow event when no LSE H3A channel takes it;
 *   FLEXCC_INT_STATUS OVERFLOW_IF_* and the FCC output overflow event for
 *   each enabled FCC output interface no enabled LSE output channel takes;
 *   the LSE output frame-start event; LSE STATUS_IDLE_MODE shows the
 *   enabled channels active during the frame; the debug status events
 *   (SOF/SOL/EOL/EOF, VS/VE/HS/HE) that their DBG_CTL enables; GLBCE
 *   filtering (FILT_START, FILT_DONE) after each frame with GLBCE on.
 * - GLBCE one-shot (sheet 248 GLBCE_MODE.OST): with OST set GLBCE turns
 *   itself off after each frame (CONTROL0.ONOFF cleared at frame end).
 * - LSE DST_BUF_CFG_j.CH_DISABLED of a chroma channel whose luma channel
 *   has YUV422_OUT_EN set.
 * - LSE STATUS_ERROR VM_RD_ERR / VM_WR_ERR (sheet 248 STATUS_ERROR, "last
 *   error status"): a non-zero VBUSM status on the named GPIO input
 *   "viss-sl2-err" (line = status 1-7, + 8 for a write, + 16 * channel;
 *   the SL2 side connects it) is kept with its channel and pulses INTD
 *   event VISS0_LSE_SL2_RD_ERR (0.21) / _WR_ERR (0.22).  VPORT_IN_ERR
 *   (the on-the-fly VPORT input from CSI) never sets: no VPORT input.
 * No pixel is read or computed: H3A, histogram and PSA results are not
 * produced, and no overflow, blanking, sync or VPORT protocol error occurs.
 *
 * HW-VERIFY(vpac-viss): VISS_FUSE_STATUS reads 0 on the J784S4 (GLBCE_DISABLE 0: GLBCE present, which the model has; NIKON_DISABLE 0: the H3A extra features present); TI: sheet 248 VISS_FUSE_STATUS reset 0h from mod_g_rst_n, "Shouldn't be captured into TRM", the fuse values of this part are silent; check: on an EVM with VPAC0 powered read 0x03900004
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "system/memory.h"
#include "ti-j784s4-vpac-viss.h"

#define VISS_BASE               0x100000
#define VISS_SIZE               0x100000

/* VISS top (sheet 248 MMR_CFG_VISS_TOP) */
#define VISS_CNTL               0x100010
#define   GLBCE_EN              BIT(0)
#define   NSF4V_EN              BIT(1)
#define   CAC_EN                BIT(2)
#define FCP2_CNTL               0x100040
#define LSEOUT_MUX_CNTL         0x100044
#define   FCP2_PIXCLK_EN        BIT(0)
#define VISS_DBG_CTL            0x100080
#define   PRTL_WR_EN            BIT(1)
#define VISS_DBG_STAT           0x100084
#define   PRTL_WR               BIT(1)
#define GLBCE_INT_STAT          0x100108
#define   GLBCE_FILT_START      BIT(2)
#define   GLBCE_FILT_DONE       BIT(3)
#define NSF4V_INT_STAT          0x100180
#define   NSF4V_RAWHIST_CFG_ERR BIT(2)

/* VISS LSE (sheet 248 VPAC_VISS_LSE_CFG_VP) */
#define LSE_STATUS_ERROR        0x100404
#define LSE_STATUS_IDLE_MODE    0x100408
#define LSE_SRC_VPIN_CFG        0x100414
#define LSE_SRC_FRAME_SIZE      0x100418
#define LSE_SRC_BUF_BA(j)       (0x100420 + (j) * 4)
#define LSE_DST_BUF_CFG(j)      (0x100450 + (j) * 0x10)
#define   DST_YUV422_OUT_EN     BIT(28)
#define   DST_CH_DISABLED       BIT(31)
#define LSE_DST_BUF_BA(j)       (0x10045c + (j) * 0x10)
#define LSE_H3A_BUF_BA          0x1004f8
#define   LSE_BUF_ENABLE        BIT(31)

/* GLBCE core registers and statistics memory */
#define GLBCE_LO                0x103800
#define GLBCE_MODE              0x103804
#define   GLBCE_MODE_OST        BIT(0)
#define GLBCE_CONTROL0          0x103808
#define   GLBCE_ONOFF           BIT(0)
#define GLBCE_HI                0x108000

/* RAWFE */
#define RAWFE_INT_STAT          0x120198
#define RAWFE_DBG_CTL           0x120200
#define   RAWFE_XY_EN_HALT      BIT(1)
#define   RAWFE_XY_EN_EVENT     BIT(2)
#define   RAWFE_LSE_SLV_STALL   BIT(7)
#define RAWFE_DBG_HWBP          0x120204
#define RAWFE_DBG_STAT1         0x120208
#define   RAWFE_XY_HALT         BIT(1)
#define   RAWFE_XY_EVENT        BIT(2)
#define RAWFE_DBG_STAT2         0x12020c
#define   RAWFE_POS_MASK        0x1fff1fff
#define H3A_PCR                 0x120404
#define   H3A_AF_EN             BIT(0)
#define   H3A_BUSYAF            BIT(15)
#define   H3A_AEW_EN            BIT(16)
#define   H3A_BUSYAEAWB         BIT(18)
#define   H3A_OVF               BIT(21)
#define H3A_ADVANCED            0x12047c
#define   H3A_ADV_AF_MODE       BIT(0)
#define   H3A_ADV_AEW_MODE      BIT(4)
#define   H3A_ADV_ID_SHIFT      16  /* sheet 248: ID [31:16] */
#define   H3A_ADV_ID_SHIFT_TRM  15  /* TRM 6.7.3.2.4.6.5.1: [31:15] */
#define   H3A_ADV_ID_AF         0xca00
#define   H3A_ADV_ID_AEW        0xdc00

/* FCP; FCP2's CFA and FCC are at +0x60000, its EE at +0x10000 */
#define FCP2                    0x60000
#define FCP2_EE                 0x10000
#define CFA_INT_STATUS          0x109dd0
#define CFA_DEBUG_CTL           0x10a000
#define CFA_DEBUG_STATUS        0x10a004
#define FCC_CFG_1               0x110004
#define FCC_CFG_2               0x110008
#define FCC_INT_STATUS          0x110068
#define   FCC_HIST_READ_ERR     BIT(11)
#define FCC_DEBUG_CTL           0x110100
#define FCC_DEBUG_STATUS        0x110104
#define FCC_HIST_FIRST          0x113800
#define FCC_HIST_LAST           0x113bfc
#define EE_INT_STATUS           0x150100

/* NSF4V raw histogram (sheet 248 NSF4VCORE_HIST_CTRL) */
#define HIST_CTRL               0x1405f0
#define   HIST_EN               BIT(0)
#define   HIST_BANK             BIT(5)
#define   HIST_LUT_EN           BIT(8)
#define RAWHIST_FIRST           0x140800
#define RAWHIST_LAST            0x1409fc

/* CAC */
#define CAC_INT_STAT            0x180080
#define CAC_DBG_CTL             0x180100
#define CAC_DBG_STAT            0x180104

#define DBG_EN                  BIT(0)

/* INTD group 0 bits (sheet 248 ENABLE_REG_LEVEL_VPAC_OUT_n_0) */
#define EV_VISS                 0
#define EV_RAWFE_CFG_ERR        0
#define EV_H3A_AEW              1
#define EV_H3A_AF               2
#define EV_H3A                  3
#define EV_H3A_BUF_OVF          4
#define EV_NSF4V_LINEMEM_ERR    5
#define EV_GLBCE_CFG_ERR        8
#define EV_GLBCE_FILT_START     9
#define EV_GLBCE_FILT_DONE      10
#define EV_FCFA_CFG_ERR         14
#define EV_FCC_CFG_ERR          15
#define EV_FCC_OUTIF_OVF        16
#define EV_FCC_HIST_READ_ERR    17
#define EV_EE_CFG_ERR           18
#define EV_LSE_SL2_RD_ERR       21
#define EV_LSE_SL2_WR_ERR       22
#define EV_LSE_OUT_FR_START     24
#define EV_CAC_CFG_ERR          26
#define EV_NONE                 (-1)

/* viss_track: histogram reads begun at the first location */
#define TRACK_RAWHIST           BIT(0)
#define TRACK_FCC_HIST          BIT(1)
#define TRACK_FCC2_HIST         BIT(2)

/* The VISS sub-block an entry belongs to: it counts only when that is on */
enum {
    BLK_ANY,
    BLK_GLBCE,
    BLK_NSF4V,
    BLK_CAC,
    BLK_FCP2,
    BLK_RAWHIST,        /* HIST_CTRL.HIST_EN */
    BLK_RAWHIST_LUT,    /* HIST_CTRL.HIST_EN and LUT_EN */
};

enum {
    ACC_ANY,
    ACC_WR,
    ACC_RD,
};

typedef struct VissCfgErr {
    uint32_t lo, hi;    /* [lo, hi) in the VPAC window */
    uint8_t acc;        /* which accesses count */
    uint8_t blk;
    uint32_t cond;      /* 0, or a register: counts if (cond & cond_mask) */
    uint32_t cond_mask;
    uint32_t stat;      /* the sub-block's status register */
    uint8_t bit;
    int8_t ev;          /* INTD group 0 bit */
} VissCfgErr;

#define FCC_CFG_ERR(fcp, blk, lo, hi, mask, bit) \
    { (fcp) + (lo), (fcp) + (hi), ACC_ANY, blk, (fcp) + FCC_CFG_2, mask, \
      (fcp) + FCC_INT_STATUS, bit, EV_FCC_CFG_ERR }
#define CFA_CFG_ERR(fcp, blk, lo, hi, acc, bit) \
    { (fcp) + (lo), (fcp) + (hi), acc, blk, 0, 0, \
      (fcp) + CFA_INT_STATUS, bit, EV_FCFA_CFG_ERR }
#define EE_CFG_ERR(fcp, blk, lo, hi, bit) \
    { (fcp) + (lo), (fcp) + (hi), ACC_ANY, blk, 0, 0, \
      (fcp) + EE_INT_STATUS, bit, EV_EE_CFG_ERR }

/*
 * HW-VERIFY(vpac-viss): a configuration access counts as "during the active frame" for the whole time the VISS HWA0 task runs (PIPE_EN to the frame's end, VISS enabled), reads and writes alike, also where TI limits it to the active line or to writes in horizontal blanking; TI: TRM 6.7.3.1.12.2 Table 6-133 and 6.7.3.2.3.1 Table 6-136 (line/blanking windows), the model has no line timing; check: on an EVM start a VISS m2m frame and read RAWFE PWL LUT1 (0x03921800) once in vertical blanking and once mid-frame: RAWFE_INT_STAT (0x03920198) bit 0 only after the second
 * HW-VERIFY(vpac-viss): the GLBCE registers that are not shadowed are its four LUTs (LUT_FI, REV_PERCEPT, FWD_PERCEPT, WDR_GAMMA); TI: TRM 6.7.3.1.8.4.1 "LUTs must not be changed during the active frames", which GLBCE registers are shadowed is silent; check: on an EVM write GLBCE_STRENGTH_IR (0x039038C0) and then GLBCE_LUT_FI_00 (0x0390382C) mid-frame and read GLBCE_INT_STAT (0x03900108) bit 0 after each
 * HW-VERIFY(vpac-viss): the FCP2 errors raise the same INTD events as FCP's (FCFA_CFG_ERR, FCC_CFG_ERR, EE_CFG_ERR), the NSF4V LUT and the raw-histogram errors raise none, and CAC's LUT error is VISS0_CR_CFG_ERR (group 0 bit 26); TI: the INTD map of sheet 248 has one bit per error kind and names none for FCP2 or NSF4V LUT, CR is not spelled out; check: on an EVM with FCP2_CNTL.PIXCLK_EN set access FCP2 CFA LUT (0x03968000) mid-frame and read STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500) bit 14
 * HW-VERIFY(vpac-viss): the FCC 12-to-8 LUTs Y8R8, C8G8, S8B8 are LUT_12TO80, 81, 82 and count as enabled with FLEXCC_CFG_2 Y8LUTEN or RGB8LUTEN, C8LUTEN, SATLUTEN; the contrast LUTs C1-C3 are CONTRAST0-2 with CONTRASTEN; TI: sheet 248 FLEXCC_INT_STATUS and FLEXCC_CFG_2 name them apart, the pairing is silent; check: on an EVM with only C8LUTEN set access FLEXCC_C8G8 LUT (0x03912800) mid-frame and read FLEXCC_INT_STATUS (0x03910068)
 */
static const VissCfgErr viss_cfg_err[] = {
    /* RAWFE (Table 6-136), RAWFE_INT_STAT */
    { 0x121800, 0x121d00, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 0,
      EV_RAWFE_CFG_ERR },                               /* PWL LUT1 */
    { 0x121000, 0x121500, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 1,
      EV_RAWFE_CFG_ERR },                               /* PWL LUT2 */
    { 0x120800, 0x120d00, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 2,
      EV_RAWFE_CFG_ERR },                               /* PWL LUT3 */
    { 0x122000, 0x122500, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 3,
      EV_RAWFE_CFG_ERR },                               /* WDR LUT */
    { 0x122800, 0x122d00, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 4,
      EV_RAWFE_CFG_ERR },                               /* H3A LUT */
    { 0x132000, 0x134000, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 5,
      EV_RAWFE_CFG_ERR },                               /* H3A line RAM */
    { 0x130000, 0x132000, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 6,
      EV_RAWFE_CFG_ERR },                               /* H3A accum RAM */
    { 0x123000, 0x123400, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 7,
      EV_RAWFE_CFG_ERR },                               /* DPC LUT */
    { 0x124000, 0x126000, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 8,
      EV_RAWFE_CFG_ERR },                               /* DPC line RAM */
    { 0x128000, 0x12cc00, ACC_ANY, BLK_ANY, 0, 0, RAWFE_INT_STAT, 9,
      EV_RAWFE_CFG_ERR },                               /* LSC table */
    /* GLBCE: LUTs (non-shadowed, writes) and statistics memory */
    { 0x10382c, 0x1038b0, ACC_WR, BLK_GLBCE, 0, 0, GLBCE_INT_STAT, 0,
      EV_GLBCE_CFG_ERR },                               /* LUT_FI */
    { 0x1038c8, 0x103ad0, ACC_WR, BLK_GLBCE, 0, 0, GLBCE_INT_STAT, 0,
      EV_GLBCE_CFG_ERR },                               /* REV/FWD_PERCEPT */
    { 0x103ad4, 0x103ed8, ACC_WR, BLK_GLBCE, 0, 0, GLBCE_INT_STAT, 0,
      EV_GLBCE_CFG_ERR },                               /* WDR_GAMMA_LUT */
    { 0x104000, 0x108000, ACC_ANY, BLK_GLBCE, 0, 0, GLBCE_INT_STAT, 1,
      EV_GLBCE_CFG_ERR },                               /* STATMEM */
    /* NSF4V: histogram LUT (in use: TRM 6.7.3.1.8.3), line memory */
    { 0x141000, 0x141500, ACC_ANY, BLK_RAWHIST_LUT, 0, 0, NSF4V_INT_STAT, 1,
      EV_NONE },
    { 0x144000, 0x148000, ACC_RD, BLK_NSF4V, 0, 0, NSF4V_INT_STAT, 0,
      EV_NSF4V_LINEMEM_ERR },
    /* CAC LUT */
    { 0x182000, 0x184000, ACC_ANY, BLK_CAC, 0, 0, CAC_INT_STAT, 0,
      EV_CAC_CFG_ERR },
    /* FCP and FCP2: CFA LUT, line RAM, FIR registers, DLUTs, CLUTs */
    CFA_CFG_ERR(0, BLK_ANY, 0x108000, 0x108500, ACC_ANY, 0),
    CFA_CFG_ERR(0, BLK_ANY, 0x10c000, 0x10e000, ACC_ANY, 1),
    CFA_CFG_ERR(0, BLK_ANY, 0x10900c, 0x109d8c, ACC_WR, 2),
    CFA_CFG_ERR(0, BLK_ANY, 0x158000, 0x15c000, ACC_ANY, 3),
    CFA_CFG_ERR(0, BLK_ANY, 0x10ac00, 0x10c000, ACC_ANY, 4),
    CFA_CFG_ERR(FCP2, BLK_FCP2, 0x108000, 0x108500, ACC_ANY, 0),
    CFA_CFG_ERR(FCP2, BLK_FCP2, 0x10c000, 0x10e000, ACC_ANY, 1),
    CFA_CFG_ERR(FCP2, BLK_FCP2, 0x10900c, 0x109d8c, ACC_WR, 2),
    { 0x15c000, 0x160000, ACC_ANY, BLK_FCP2, 0, 0, FCP2 + CFA_INT_STATUS, 3,
      EV_FCFA_CFG_ERR },                                /* FCP2 DLUTs */
    CFA_CFG_ERR(FCP2, BLK_FCP2, 0x10ac00, 0x10c000, ACC_ANY, 4),
    /* FCC: contrast and 12-to-8 LUTs while enabled */
    FCC_CFG_ERR(0, BLK_ANY, 0x110800, 0x110c04, BIT(8), 5),
    FCC_CFG_ERR(0, BLK_ANY, 0x111000, 0x111404, BIT(8), 6),
    FCC_CFG_ERR(0, BLK_ANY, 0x111800, 0x111c04, BIT(8), 7),
    FCC_CFG_ERR(0, BLK_ANY, 0x112000, 0x112404, BIT(1) | BIT(2), 8),
    FCC_CFG_ERR(0, BLK_ANY, 0x112800, 0x112c04, BIT(0), 9),
    FCC_CFG_ERR(0, BLK_ANY, 0x113000, 0x113404, BIT(3), 10),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x110800, 0x110c04, BIT(8), 5),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x111000, 0x111404, BIT(8), 6),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x111800, 0x111c04, BIT(8), 7),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x112000, 0x112404, BIT(1) | BIT(2), 8),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x112800, 0x112c04, BIT(0), 9),
    FCC_CFG_ERR(FCP2, BLK_FCP2, 0x113000, 0x113404, BIT(3), 10),
    /* EE: LUT and line RAM */
    EE_CFG_ERR(0, BLK_ANY, 0x152000, 0x154000, 0),
    EE_CFG_ERR(0, BLK_ANY, 0x154000, 0x156000, 1),
    EE_CFG_ERR(FCP2_EE, BLK_FCP2, 0x152000, 0x154000, 0),
    EE_CFG_ERR(FCP2_EE, BLK_FCP2, 0x154000, 0x156000, 1),
};

/* Debug status events of a frame: stat |= ctl & mask when ctl.DBG_EN */
typedef struct VissDbg {
    uint32_t ctl, stat;
    uint8_t blk;
    uint32_t start, end;
} VissDbg;

/*
 * HW-VERIFY(vpac-viss): a VISS frame sets each start-of-frame/line debug event (SOF, SOL, VS, HS, PIPE_ADV) at its start and each end event (EOF, EOL, VE, HE, FCC EOP) at its end, once, when DBG_EN and the event's enable are set and the sub-block is on (GLBCE_EN, NSF4V_EN, CAC_EN, FCP2 PIXCLK_EN); an FCC interface's EOL/EOF only with its OUTEN field non-zero; no STALL, X_Y, DPC_OTF or LSE stall event; TI: sheet 248 *_DBG_CTL / *_DBG_STAT (each event "set on" its frame point), which ones a frame with no stall produces is silent; check: on an EVM set GLBCE_DBG_CTL (0x0390010C) = 0x1F, run one VISS frame with GLBCE_EN and read GLBCE_DBG_STAT (0x03900110): 0x1E means the model is right
 */
static const VissDbg viss_dbg[] = {
    { 0x10010c, 0x100110, BLK_GLBCE, 0x06, 0x18 },     /* GLBCE */
    { 0x100184, 0x100188, BLK_NSF4V, 0x06, 0x18 },     /* NSF4V */
    { CAC_DBG_CTL, CAC_DBG_STAT, BLK_CAC, 0x06, 0x18 },
    { RAWFE_DBG_CTL, RAWFE_DBG_STAT1, BLK_ANY, 0x828, 0x50 },
    { CFA_DEBUG_CTL, CFA_DEBUG_STATUS, BLK_ANY, 0x06, 0 },
    { FCP2 + CFA_DEBUG_CTL, FCP2 + CFA_DEBUG_STATUS, BLK_FCP2, 0x06, 0 },
    { FCC_DEBUG_CTL, FCC_DEBUG_STATUS, BLK_ANY, 0, 0x1ffc },
    { FCP2 + FCC_DEBUG_CTL, FCP2 + FCC_DEBUG_STATUS, BLK_FCP2, 0, 0x1ffc },
};

static uint32_t viss_rd(TIJ784S4VpacState *s, hwaddr off)
{
    uint32_t *w = ti_vpac_word(s, off);

    return w ? *w : 0;
}

static void viss_set(TIJ784S4VpacState *s, hwaddr off, uint32_t bits)
{
    uint32_t *w = ti_vpac_word(s, off);

    if (w) {
        *w |= bits;
    }
}

static void viss_clr(TIJ784S4VpacState *s, hwaddr off, uint32_t bits)
{
    uint32_t *w = ti_vpac_word(s, off);

    if (w) {
        *w &= ~bits;
    }
}

static bool viss_blk_on(TIJ784S4VpacState *s, int blk)
{
    uint32_t cntl = viss_rd(s, VISS_CNTL);

    switch (blk) {
    case BLK_GLBCE:
        return cntl & GLBCE_EN;
    case BLK_NSF4V:
        return cntl & NSF4V_EN;
    case BLK_CAC:
        return cntl & CAC_EN;
    case BLK_FCP2:
        return viss_rd(s, FCP2_CNTL) & FCP2_PIXCLK_EN;
    case BLK_RAWHIST:
        return viss_rd(s, HIST_CTRL) & HIST_EN;
    case BLK_RAWHIST_LUT:
        return (viss_rd(s, HIST_CTRL) & (HIST_EN | HIST_LUT_EN)) ==
               (HIST_EN | HIST_LUT_EN);
    }
    return true;
}

/* A configuration access to @off while a VISS frame is active */
static void viss_cfg_access(TIJ784S4VpacState *s, hwaddr off, bool write)
{
    bool active = ti_vpac_hwa_busy(s, 0);

    for (unsigned i = 0; active && i < ARRAY_SIZE(viss_cfg_err); i++) {
        const VissCfgErr *e = &viss_cfg_err[i];

        if (off < e->lo || off >= e->hi ||
            (e->acc == ACC_WR && !write) || (e->acc == ACC_RD && write) ||
            !viss_blk_on(s, e->blk) ||
            (e->cond && !(viss_rd(s, e->cond) & e->cond_mask))) {
            continue;
        }
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: VISS %s of "
                      "0x%" HWADDR_PRIx " during an active frame\n",
                      s->instance, write ? "write" : "read", off);
        viss_set(s, e->stat, BIT(e->bit));
        if (e->ev != EV_NONE) {
            ti_vpac_event(s, EV_VISS, e->ev);
        }
    }
}

/* Histogram reads: begun at the first location, done at the last */
static void viss_hist_read(TIJ784S4VpacState *s, hwaddr off)
{
    switch (off) {
    case RAWHIST_FIRST:
        s->viss_track |= TRACK_RAWHIST;
        break;
    case RAWHIST_LAST:
        s->viss_track &= ~TRACK_RAWHIST;
        break;
    case FCC_HIST_FIRST:
        s->viss_track |= TRACK_FCC_HIST;
        break;
    case FCC_HIST_LAST:
        s->viss_track &= ~TRACK_FCC_HIST;
        break;
    case FCP2 + FCC_HIST_FIRST:
        s->viss_track |= TRACK_FCC2_HIST;
        break;
    case FCP2 + FCC_HIST_LAST:
        s->viss_track &= ~TRACK_FCC2_HIST;
        break;
    }
}

/* GLBCE bypass: TRM 6.7.3.1.8.4.2 */
static bool viss_glbce_gated(TIJ784S4VpacState *s, hwaddr off, bool write)
{
    if (off < GLBCE_LO || off >= GLBCE_HI ||
        (viss_rd(s, VISS_CNTL) & GLBCE_EN)) {
        return false;
    }
    /* HW-VERIFY(vpac-viss): an access to the GLBCE window with GLBCE_EN clear changes nothing, reads 0, and only raises the INTD event VISS0_GLBCE_CFG_ERR (no GLBCE_INT_STAT bit); TI: TRM 6.7.3.1.8.4.2 "respond with error status, and 'glbce_cfg_err' interrupt will be generated", the read data and a status bit are silent; check: on an EVM with VISS_CNTL (0x03900010) = 0 read GLBCE_CFG (0x03903800) from the R5 with a data-abort handler, then read GLBCE_INT_STAT (0x03900108) and STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500) with ENABLE bit 8 set */
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: GLBCE %s of 0x%"
                  HWADDR_PRIx " with VISS_CNTL.GLBCE_EN clear: error "
                  "response\n", s->instance, write ? "write" : "read", off);
    ti_vpac_event(s, EV_VISS, EV_GLBCE_CFG_ERR);
    return true;
}

/*
 * NSF4VCORE_HIST_CTRL.BANK (sheet 248): "0 -> HW access Bank0 & Cfg MMR
 * access Bank1, 1 -> HW access Bank1 & Cfg MMR access Bank0", shadowed,
 * "updated outside of active frame".  The RAWHIST words of vals[] are the
 * bank the MMR window has; viss_hist_bank[] holds the datapath's.
 */
static void viss_hist_bank_apply(TIJ784S4VpacState *s)
{
    uint32_t want = !!(viss_rd(s, HIST_CTRL) & HIST_BANK);

    if (want == s->viss_hist_hw) {
        return;
    }
    for (int j = 0; j < TI_VPAC_VISS_HIST_WORDS; j++) {
        uint32_t *w = ti_vpac_word(s, RAWHIST_FIRST + j * 4);
        uint32_t t = *w;

        *w = s->viss_hist_bank[j];
        s->viss_hist_bank[j] = t;
    }
    s->viss_hist_hw = want;
}

static MemTxResult viss_read(void *opaque, hwaddr addr, uint64_t *data,
                             unsigned size, MemTxAttrs attrs)
{
    TIJ784S4VpacState *s = opaque;
    hwaddr off = VISS_BASE + addr;
    hwaddr word = off & ~3ULL;
    uint32_t v;

    if (viss_glbce_gated(s, word, false)) {
        *data = 0;
        return MEMTX_ERROR;
    }
    viss_cfg_access(s, word, false);
    viss_hist_read(s, word);
    v = ti_vpac_mmio_read(s, word);
    *data = extract32(v, (off & 3) * 8, size * 8);
    return MEMTX_OK;
}

/* DST_BUF_CFG_j.CH_DISABLED of the chroma channel of luma channel @j */
static void viss_lse_yuv422(TIJ784S4VpacState *s, int j)
{
    /* HW-VERIFY(vpac-viss): the YUV422-capable luma output channels of the VISS LSE are 0 (Y12) and 2 (Y8), each interleaving the next channel (1 UV12, 3 UV8), which then reads CH_DISABLED 1; TI: sheet 248 DST_BUF_CFG_j YUV422_OUT_EN "associated chroma data output channel" and CH_DISABLED, LSEOUT_MUX_CNTL names the channels, the pairing itself is silent; check: on an EVM write 0x10000000 to DST_BUF_CFG_0 (0x03900450) and read DST_BUF_CFG_1 (0x03900460) bit 31 */
    if (viss_rd(s, LSE_DST_BUF_CFG(j)) & DST_YUV422_OUT_EN) {
        viss_set(s, LSE_DST_BUF_CFG(j + 1), DST_CH_DISABLED);
    } else {
        viss_clr(s, LSE_DST_BUF_CFG(j + 1), DST_CH_DISABLED);
    }
}

/*
 * H3A_ADVANCED: AF_MODE is a stored R/W bit whose effect (advanced AF
 * statistics, not computed by the model) needs the ID key 0xCA00 or
 * 0xDC00; AEW_MODE takes a write only with the key 0xDC00 (TRM
 * 6.7.3.2.4.6.5.1: 0xCA00 in the ID field, then AF_MODE can be used;
 * sheet 248 H3A_ADVANCED: AF_MODE R/W, "no effect" unless ID is 0xCA00 or
 * 0xDC00, AEW_MODE "accessible only if ID is set to 0xDC00").  The ID a
 * write carries (non-zero) is kept as the key for this and later writes,
 * read at [31:16] (sheet 248) or at [31:15] (TRM text); ID itself reads
 * 0 (R, reset 0).
 */
static bool viss_h3a_key_ok(uint32_t id)
{
    return id == H3A_ADV_ID_AF || id == H3A_ADV_ID_AEW;
}

static uint32_t viss_h3a_advanced(TIJ784S4VpacState *s, uint32_t v)
{
    uint32_t id = v >> H3A_ADV_ID_SHIFT;
    uint32_t id15 = v >> H3A_ADV_ID_SHIFT_TRM;
    uint32_t wmask = H3A_ADV_AF_MODE;

    /* HW-VERIFY(vpac-viss): the H3A_ADVANCED ID key is accepted at either position TI gives, [31:16] (0xCA00 / 0xDC00 there) or [31:15] (the same keys shifted by 15: a write of 0x65000000 / 0x6E000000), the last non-zero ID written is kept as the key, the mode bits of the same write already see it, a write with ID 0 leaves the key, ID reads 0; AF_MODE is stored whatever the key (its effect, advanced AF statistics, would need the key and is not modelled), AEW_MODE takes a write only with the key 0xDC00, otherwise it keeps its value; TI: TRM 6.7.3.2.4.6.5.1 has software put 0xCA00 in the VISS_RAWFE_H3A_ADVANCED[31:15] ID field before using AF_MODE, sheet 248 H3A_ADVANCED ID is [31:16] (R, reset 0, bit 15 RESERVED1) and is to be set first, AF_MODE R/W does nothing unless ID holds 0xCA00 or 0xDC00 (stored, or write refused: not said), AEW_MODE can be reached only with ID 0xDC00; the two ID positions contradict each other, TI PDK 11.02 CSL `ti/csl/src/ip/vpac/V3/cslr_rawfe.h` defines ID at [31:16] as the workbook does and no TI driver read writes the key, so [31:16] is primary and [31:15] is accepted for software that follows the TRM text, and whether ID reads back, how long the key lasts and whether one write may carry both are silent; check: on an EVM write 0x00000011 to 0x0392047C and read it (0x01 = AF_MODE stored), then 0x65000000, 0x00000011, read (0x01 either way), then 0xDC000011, read (0x11), then a fresh boot with 0x6E000010, read (0x10 = the [31:15] key works) */
    if (id) {
        s->viss_h3a_key = (!viss_h3a_key_ok(id) && viss_h3a_key_ok(id15)) ?
                          id15 : id;
    }
    if (s->viss_h3a_key == H3A_ADV_ID_AEW) {
        wmask |= H3A_ADV_AEW_MODE;
    }
    return (viss_rd(s, H3A_ADVANCED) & ~wmask) | (v & wmask);
}

static MemTxResult viss_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size, MemTxAttrs attrs)
{
    TIJ784S4VpacState *s = opaque;
    hwaddr off = VISS_BASE + addr;
    hwaddr word = off & ~3ULL;
    uint32_t v = val;

    if (size < 4) {
        uint32_t sh = (off & 3) * 8;
        uint32_t bytes = MAKE_64BIT_MASK(sh, size * 8);

        /* HW-VERIFY(vpac-viss): a 1- or 2-byte write changes only its bytes of the 32-bit register (W1TC/W1TS bits of the other bytes untouched) besides setting PRTL_WR; TI: sheet 248 VISS_DBG_STAT.PRTL_WR "set on partial write", whether the write itself takes effect is silent; check: on an EVM set VISS_DBG_CTL (0x03900080) = 2, write the byte 0x12 to FCP2_CNTL (0x03900040), read FCP2_CNTL and VISS_DBG_STAT (0x03900084) */
        if (viss_rd(s, VISS_DBG_CTL) & PRTL_WR_EN) {
            viss_set(s, VISS_DBG_STAT, PRTL_WR);
        }
        v = (viss_rd(s, word) & ~bytes & ~ti_vpac_w1x_mask(word)) |
            ((v << sh) & bytes);
    }
    if (viss_glbce_gated(s, word, true)) {
        return MEMTX_ERROR;
    }
    viss_cfg_access(s, word, true);
    if (word == H3A_ADVANCED) {
        v = viss_h3a_advanced(s, v);
    }
    ti_vpac_mmio_write(s, word, v);
    if (word == LSE_DST_BUF_CFG(0) || word == LSE_DST_BUF_CFG(2)) {
        viss_lse_yuv422(s, (word - LSE_DST_BUF_CFG(0)) / 0x10);
    }
    /* HW-VERIFY(vpac-viss): a HIST_CTRL.BANK write outside a VISS frame swaps the raw-histogram banks at once, one inside a frame at the frame's end; TI: sheet 248 HIST_CTRL.BANK "Shadowed and internal control is updated outisde of active frame", when an idle VISS takes it is silent; check: on an EVM with no frame running write 0x1234 to RAWHIST HIST_0 (0x03940800), set HIST_CTRL (0x039405F0) bit 5 and read HIST_0 (0 means at once), clear bit 5 and read it again (0x1234) */
    if (word == HIST_CTRL && !ti_vpac_hwa_busy(s, 0)) {
        viss_hist_bank_apply(s);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps viss_ops = {
    .read_with_attrs = viss_read,
    .write_with_attrs = viss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

/* LSE STATUS_IDLE_MODE while a frame runs: the enabled channels, ports */
static uint32_t viss_lse_active(TIJ784S4VpacState *s)
{
    uint32_t a = 0;

    /* HW-VERIFY(vpac-viss): during a VISS frame STATUS_IDLE_MODE reads 1 for each input channel 0-2 whose SRC_BUF_BA_j.ENABLE is set, the VPORT input with SRC_VPIN_CFG.VPORT_EN, each output channel 0-4 with DST_BUF_BA_j.ENABLE, the H3A channel with H3A_BUF_BA.ENABLE, the read port with any input and the write port with any output channel, and 0 after the frame; TI: sheet 248 STATUS_IDLE_MODE "0: IDLE 1: ACTIVE" per channel, when a channel counts as active is silent; check: on an EVM read 0x03900408 while a VISS m2m frame runs and after it */
    for (int j = 0; j < 3; j++) {
        if (viss_rd(s, LSE_SRC_BUF_BA(j)) & LSE_BUF_ENABLE) {
            a |= BIT(4 + j) | BIT(0);
        }
    }
    if (viss_rd(s, LSE_SRC_VPIN_CFG) & BIT(0)) {
        a |= BIT(11);
    }
    for (int j = 0; j < 5; j++) {
        if (viss_rd(s, LSE_DST_BUF_BA(j)) & LSE_BUF_ENABLE) {
            a |= BIT(12 + j) | BIT(1);
        }
    }
    if (viss_rd(s, LSE_H3A_BUF_BA) & LSE_BUF_ENABLE) {
        a |= BIT(24) | BIT(1);
    }
    return a;
}

/* FCC EOL/EOF events of the output interfaces that are enabled */
static uint32_t viss_fcc_if_mask(TIJ784S4VpacState *s, hwaddr fcp)
{
    uint32_t cfg = viss_rd(s, fcp + FCC_CFG_1);
    uint32_t m = BIT(12);                           /* FLEXCC_EOP */

    if (cfg & BIT(11)) {
        m |= 0x3 << 2;                              /* Y12 */
    }
    for (int i = 0; i < 4; i++) {                   /* UV12 Y8R8 C8G8 S8B8 */
        if (extract32(cfg, 12 + 2 * i, 2)) {
            m |= 0x3 << (4 + 2 * i);
        }
    }
    return m;
}

/*
 * HW-VERIFY(vpac-viss): an FCC output interface (FLEXCC_CFG_1 Y12OUTEN, C12OUTEN, Y8R8OUTEN, C8G8OUTEN, S8B8OUTEN; FCP, and FCP2 with FCP2_CNTL.PIXCLK_EN) that no enabled LSE output channel takes overflows its FIFO in a frame: FLEXCC_INT_STATUS OVERFLOW_IF_<if> (R/W1TC) is set and VISS event 16 (FCC_OUTIF_OVF_ERR) fires at the frame's end. LSE output channel j (DST_BUF_BA_j.ENABLE) takes the interface LSEOUT_MUX_CNTL selects for it (Y12SEL / Y8SEL: FCP Y12, FCP2 Y12, FCP Y8, FCP2 Y8; UV12SEL / UV8SEL: FCP UV12, FCP2 UV12, FCP UV8, FCP2 UV8; S8SEL: FCP S8, FCP2 S8; Y8 = Y8R8, UV8 = C8G8, S8 = S8B8), channel 0 or 2 with YUV422_OUT_EN also channel 1's or 3's; an invalid select takes none; with the interface taken the model never overflows (no SL2 back-pressure); TI: sheet 248 FLEXCC_INT_STATUS OVERFLOW_IF_* "set when fifo overflows causing frame corruption", LSEOUT_MUX_CNTL, TRM 6.7.2.4 VISS event 16 "Merged all FCC output overflow error sources", what makes the FIFO overflow is silent; check: on an EVM with FLEXCC_CFG_1 (0x03910004) Y12OUTEN set and DST_BUF_BA_0 (0x0390045C) bit 31 clear run one PDK vhwa_viss_test frame, then read FLEXCC_INT_STATUS (0x03910068) bit 0 and STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500) bit 16
 */
static void viss_fcc_overflow(TIJ784S4VpacState *s)
{
    /* LSE channel j: select field position and its choices as (fcp2, if) */
    static const struct {
        uint8_t lsb, width, n;
        uint8_t pick[4][2];
    } mux[5] = {
        { 0, 3, 4, { { 0, 0 }, { 1, 0 }, { 0, 2 }, { 1, 2 } } },   /* Y12SEL */
        { 4, 3, 4, { { 0, 1 }, { 1, 1 }, { 0, 3 }, { 1, 3 } } },   /* UV12SEL */
        { 8, 3, 4, { { 0, 0 }, { 1, 0 }, { 0, 2 }, { 1, 2 } } },   /* Y8SEL */
        { 12, 3, 4, { { 0, 1 }, { 1, 1 }, { 0, 3 }, { 1, 3 } } },  /* UV8SEL */
        { 16, 2, 2, { { 0, 4 }, { 1, 4 } } },                      /* S8SEL */
    };
    uint32_t sel = viss_rd(s, LSEOUT_MUX_CNTL);
    uint32_t taken[2] = { 0, 0 };
    bool ovf = false;

    for (int j = 0; j < 5; j++) {
        bool on = viss_rd(s, LSE_DST_BUF_BA(j)) & LSE_BUF_ENABLE;

        if (!on && (j == 1 || j == 3)) {
            on = (viss_rd(s, LSE_DST_BUF_BA(j - 1)) & LSE_BUF_ENABLE) &&
                 (viss_rd(s, LSE_DST_BUF_CFG(j - 1)) & DST_YUV422_OUT_EN);
        }
        if (on) {
            unsigned v = extract32(sel, mux[j].lsb, mux[j].width);

            if (v < mux[j].n) {
                taken[mux[j].pick[v][0]] |= BIT(mux[j].pick[v][1]);
            }
        }
    }
    for (int f = 0; f < 2; f++) {
        hwaddr fcp = f ? FCP2 : 0;
        uint32_t cfg = viss_rd(s, fcp + FCC_CFG_1);
        uint32_t used = (cfg & BIT(11)) ? BIT(0) : 0;
        uint32_t lost;

        if (f && !viss_blk_on(s, BLK_FCP2)) {
            continue;
        }
        for (int i = 0; i < 4; i++) {           /* UV12 Y8R8 C8G8 S8B8 */
            if (extract32(cfg, 12 + 2 * i, 2)) {
                used |= BIT(1 + i);
            }
        }
        lost = used & ~taken[f];
        if (lost) {
            viss_set(s, fcp + FCC_INT_STATUS, lost);
            ovf = true;
        }
    }
    if (ovf) {
        ti_vpac_event(s, EV_VISS, EV_FCC_OUTIF_OVF);
    }
}

static void viss_dbg_events(TIJ784S4VpacState *s, bool start)
{
    for (unsigned i = 0; i < ARRAY_SIZE(viss_dbg); i++) {
        const VissDbg *d = &viss_dbg[i];
        uint32_t ctl = viss_rd(s, d->ctl);
        uint32_t m = start ? d->start : d->end;

        if (!(ctl & DBG_EN) || !viss_blk_on(s, d->blk)) {
            continue;
        }
        if (d->ctl == FCC_DEBUG_CTL || d->ctl == FCP2 + FCC_DEBUG_CTL) {
            m &= viss_fcc_if_mask(s, d->ctl - FCC_DEBUG_CTL);
        }
        viss_set(s, d->stat, ctl & m);
    }
}

static void viss_hist_check(TIJ784S4VpacState *s, uint32_t track,
                            hwaddr fcp)
{
    if (s->viss_track & track) {
        s->viss_track &= ~track;
        viss_set(s, fcp + FCC_INT_STATUS, FCC_HIST_READ_ERR);
        ti_vpac_event(s, EV_VISS, EV_FCC_HIST_READ_ERR);
    }
}

/*
 * RAWFE debug events of the frame start that depend on the frame:
 * X_Y_EVENT / X_Y_HALT for a DBG_HWBP position inside the frame and
 * LSE_SLV_STALL for a frame with no LSE input.
 *
 * HW-VERIFY(vpac-viss): a VISS frame reaches the DBG_HWBP pixel when X_POS < SRC_FRAME_SIZE.WIDTH and Y_POS < HEIGHT (LSE SRC_FRAME_SIZE, both non-zero); with RAWFE_DBG_CTL.DBG_EN and X_Y_EN_EVENT it sets DBG_STAT1.X_Y_EVENT, with X_Y_EN_HALT it sets X_Y_HALT, DBG_STAT2 reads the HWBP position and the frame does not end until X_Y_EN_HALT is cleared (then it runs on to its done); with no halt DBG_STAT2 reads the frame's last pixel after the frame; TI: TRM 6.7.3.2.3.2 Table 6-137 X_Y_EVENT_MATCH "x-y pixel position has reached the start of rawfe pipeline", sheet 248 DBG_CTL X_Y_EN_HALT "Halts Pipe, clear this bit to resume", DBG_STAT2 "current x,y position in frame", which frame size RAWFE counts and STAT2 between frames are silent; check: on an EVM set RAWFE_DBG_HWBP (0x03920204) = 0x00100020, RAWFE_DBG_CTL (0x03920200) = 0x3, run a 64x32 VISS m2m frame, read DBG_STAT1 (0x03920208, 0x2 expected) and DBG_STAT2 (0x0392020C, 0x00100020) while no frame done comes, then write DBG_CTL = 0x1: the frame done follows
 * HW-VERIFY(vpac-viss): a VISS frame with no LSE input (no SRC_BUF_BA_j.ENABLE, no SRC_VPIN_CFG.VPORT_EN) is one in which the LSE sends no pixel data: with DBG_EN and LSE_SLV_STALL_EN_EVENT it sets DBG_STAT1.LSE_SLV_STALL_EVENT at its start; the LSE master/target stalls and DPC_OTF never occur (no back-pressure, no pixels); TI: TRM 6.7.3.2.3.2 Table 6-137 LSE_INTERFACE_IDLE "no data within a frame", sheet 248 LSE_SLV_STALL "lse not sending data in frame on pixel I/F", what counts as no data is silent; check: on an EVM with all LSE input channels disabled set RAWFE_DBG_CTL (0x03920200) = 0x81, start the VISS HTS pipeline and read DBG_STAT1 (0x03920208) bit 7
 */
static void viss_rawfe_dbg_start(TIJ784S4VpacState *s)
{
    uint32_t ctl = viss_rd(s, RAWFE_DBG_CTL);
    uint32_t size = viss_rd(s, LSE_SRC_FRAME_SIZE);
    uint32_t bp = viss_rd(s, RAWFE_DBG_HWBP) & RAWFE_POS_MASK;
    uint32_t w = extract32(size, 0, 13), h = extract32(size, 16, 13);
    bool match = w && h && extract32(bp, 0, 13) < w &&
                 extract32(bp, 16, 13) < h;

    if (!(ctl & DBG_EN)) {
        return;
    }
    if (!(viss_lse_active(s) & (BIT(4) | BIT(5) | BIT(6) | BIT(11)))) {
        viss_set(s, RAWFE_DBG_STAT1, ctl & RAWFE_LSE_SLV_STALL);
    }
    if (!match) {
        return;
    }
    viss_set(s, RAWFE_DBG_STAT1,
             (ctl & RAWFE_XY_EN_EVENT) ? RAWFE_XY_EVENT : 0);
    if (ctl & RAWFE_XY_EN_HALT) {
        viss_set(s, RAWFE_DBG_STAT1, RAWFE_XY_HALT);
        *ti_vpac_word(s, RAWFE_DBG_STAT2) = bp;
        s->viss_xy_halt = 1;
    }
}

/* The VISS frame is halted at the DBG_HWBP pixel (X_Y_EN_HALT still set) */
bool ti_vpac_viss_held(TIJ784S4VpacState *s)
{
    return s->viss_xy_halt && (viss_rd(s, RAWFE_DBG_CTL) & RAWFE_XY_EN_HALT);
}

void ti_vpac_viss_frame(TIJ784S4VpacState *s, bool start)
{
    uint32_t pcr = viss_rd(s, H3A_PCR);

    if (start) {
        /* TRM 6.7.3.2.4.6.8: BUSY set at the start of frame if enabled */
        viss_set(s, H3A_PCR, ((pcr & H3A_AF_EN) ? H3A_BUSYAF : 0) |
                             ((pcr & H3A_AEW_EN) ? H3A_BUSYAEAWB : 0));
        *ti_vpac_word(s, LSE_STATUS_IDLE_MODE) = viss_lse_active(s);
        viss_dbg_events(s, true);
        viss_rawfe_dbg_start(s);
        /* HW-VERIFY(vpac-viss): at each VISS frame start with HIST_CTRL.HIST_EN the datapath's raw-histogram bank is cleared to 0 (the model counts no pixels, so it stays 0), the MMR bank is untouched; TI: TRM 6.7.3.1.8.3 sets a smallest frame width of 128 because the histogram memory is initialised when a frame starts, the value it is initialised to is silent; check: on an EVM write 0x1234 to HIST_0 (0x03940800), flip HIST_CTRL (0x039405F0) BANK, run one VISS frame with HIST_EN and a black image, flip BANK back and read HIST_0 (0 means cleared) */
        if (viss_blk_on(s, BLK_RAWHIST)) {
            memset(s->viss_hist_bank, 0, sizeof(s->viss_hist_bank));
        }
        /* TRM 6.7.3.1.12.2 HISTOGRAM: not read to the end by the next SOF */
        viss_hist_check(s, TRACK_FCC_HIST, 0);
        if (viss_blk_on(s, BLK_FCP2)) {
            viss_hist_check(s, TRACK_FCC2_HIST, FCP2);
        }
        ti_vpac_event(s, EV_VISS, EV_LSE_OUT_FR_START);
        return;
    }

    viss_clr(s, H3A_PCR, H3A_BUSYAF | H3A_BUSYAEAWB);
    *ti_vpac_word(s, LSE_STATUS_IDLE_MODE) = 0;
    viss_dbg_events(s, false);
    s->viss_xy_halt = 0;
    {
        uint32_t size = viss_rd(s, LSE_SRC_FRAME_SIZE);

        if (extract32(size, 0, 13) && extract32(size, 16, 13)) {
            *ti_vpac_word(s, RAWFE_DBG_STAT2) = (size - 0x10001) &
                                                RAWFE_POS_MASK;
        }
    }
    /* HW-VERIFY(vpac-viss): the RAWFE_H3A_AEW and _AF events fire at the end of each frame their engine (PCR AEW_EN / AF_EN) is on, and RAWFE_H3A with either; TI: TRM 6.7.3.2.4.6.8 "an interrupt event at the end of processing each frame", how the three INTD bits split it is silent; check: on an EVM with only AEW_EN run one VISS frame and read STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500) bits 1-3 */
    if (pcr & H3A_AEW_EN) {
        ti_vpac_event(s, EV_VISS, EV_H3A_AEW);
    }
    if (pcr & H3A_AF_EN) {
        ti_vpac_event(s, EV_VISS, EV_H3A_AF);
    }
    if (pcr & (H3A_AEW_EN | H3A_AF_EN)) {
        ti_vpac_event(s, EV_VISS, EV_H3A);
    }
    /* HW-VERIFY(vpac-viss): a frame with an H3A engine on (PCR AF_EN or AEW_EN) while the LSE H3A output channel is off (H3A_BUF_BA.ENABLE 0) overflows the H3A output buffer: PCR.OVF is set (R/W1TC) and the RAWFE_H3A_BUF_OVRFLOW event fires at the frame's end; with the channel on the model never overflows (it does not model SL2 back-pressure); TI: sheet 248 H3A_PCR.OVF "H3A module overflow status bit ... while writing out the data", TRM 6.7.3.2.3.1 H3A_BUF_OVRFLOW_PULSE_INTR "Generated when an overflow occurs in the H3a output buffer" and 6.7.2.4 VISS event 4, what makes the buffer overflow and when OVF is set are silent; check: on an EVM with AEW_EN in H3A_PCR (0x03920404) and H3A_BUF_BA (0x039004F8) bit 31 clear run one PDK vhwa_viss_test frame, then read 0x03920404 bit 21 and STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500) bit 4 */
    if ((pcr & (H3A_AEW_EN | H3A_AF_EN)) &&
        !(viss_rd(s, LSE_H3A_BUF_BA) & LSE_BUF_ENABLE)) {
        viss_set(s, H3A_PCR, H3A_OVF);
        ti_vpac_event(s, EV_VISS, EV_H3A_BUF_OVF);
    }
    viss_fcc_overflow(s);
    /* HW-VERIFY(vpac-viss): with GLBCE on, GLBCE filters after each frame and that ends at once: GLBCE_INT_STAT FILT_START, FILT_DONE and their INTD events; TI: TRM 6.7.3.1.12.2 "active frame window is from VS_IN to Filter done", sheet 248 GLBCE_INT_STAT FILT_START / FILT_DONE, the filter's length is silent; check: on an EVM with GLBCE_EN run one VISS frame and read GLBCE_INT_STAT (0x03900108) */
    if (viss_blk_on(s, BLK_GLBCE)) {
        viss_set(s, GLBCE_INT_STAT, GLBCE_FILT_START | GLBCE_FILT_DONE);
        ti_vpac_event(s, EV_VISS, EV_GLBCE_FILT_START);
        ti_vpac_event(s, EV_VISS, EV_GLBCE_FILT_DONE);
        /* HW-VERIFY(vpac-viss): one-shot mode turns GLBCE off by clearing CONTROL0.ONOFF at the frame's end, MODE.OST itself stays set and the statistics are kept; TI: sheet 248 GLBCE_MODE.OST "One shot mode turns itself off after each frame ... only controls the enable signal", whether the ONOFF bit reads back 0 is silent; check: on an EVM with GLBCE_EN, GLBCE_MODE (0x03903804) = 1 and GLBCE_CONTROL0 (0x03903808) = 9 run one VISS frame and read CONTROL0: 8 means the model is right */
        if (viss_rd(s, GLBCE_MODE) & GLBCE_MODE_OST) {
            viss_clr(s, GLBCE_CONTROL0, GLBCE_ONOFF);
        }
    }
    /* HW-VERIFY(vpac-viss): the raw histogram and its LUT count as in use with NSF4VCORE_HIST_CTRL.HIST_EN (the LUT also with LUT_EN), whatever VISS_CNTL.NSF4V_EN; TI: TRM 6.7.3.1.8.3 (Figure 6-57) DWB and RawHistogram enable independently of NSF4V, sheet 248 NSF4V_INT_STAT LUT_CFG_ERR "while NSF data path using LUT" and HIST_CTRL LUT_EN, whether NSF4V_EN 0 also stops the histogram is silent; check: on an EVM with VISS_CNTL (0x03900010) = 0 and HIST_CTRL (0x039405F0) = 0x2101 write RAWHIST LUT 0 (0x03941000) mid-frame and read NSF4V_INT_STAT (0x03900180) bit 1 */
    /* HW-VERIFY(vpac-viss): a raw-histogram read begun at HIST_0 and not finished at HIST_127 is an error at the first frame end after it began; TI: sheet 248 NSF4V_INT_STAT RAWHIST_CFG_ERR "before end of next frame", which frame counts as next when the read begins mid-frame is silent; check: on an EVM read only RAWHIST HIST_0 (0x03940800), run one VISS frame with NSF4V_EN and read NSF4V_INT_STAT (0x03900180) bit 2 */
    if (s->viss_track & TRACK_RAWHIST) {
        s->viss_track &= ~TRACK_RAWHIST;
        if (viss_blk_on(s, BLK_RAWHIST)) {
            viss_set(s, NSF4V_INT_STAT, NSF4V_RAWHIST_CFG_ERR);
        }
    }
    viss_hist_bank_apply(s);            /* BANK written during the frame */
}

void ti_vpac_viss_reset(TIJ784S4VpacState *s)
{
    s->viss_track = 0;
    s->viss_h3a_key = 0;
    s->viss_hist_hw = 0;
    s->viss_xy_halt = 0;
    memset(s->viss_hist_bank, 0, sizeof(s->viss_hist_bank));
}

/*
 * HW-VERIFY(vpac-viss): an SL2 error response of the VISS LSE neither stops nor ends the VISS frame; a later error overwrites the kept channel and status of its direction and a status of 0 changes nothing; the write channel number counts the LSE output channels 0-4 and the H3A channel as 5, the read channel number the input channels 0-2; TI: sheet 248 STATUS_ERROR "VBUSM I/F Last Read/Write Error Status", [4:3] / [14:11] "Channel Number", the numbering of the channels and what the LSE does with the failed transfer are silent; check: on an EVM point VISS LSE DST_BUF_BA_1 (0x0390046C) outside the SL2, run a PDK vhwa_viss_test frame and read 0x03900404 and STATUS_REG_LEVEL_VPAC_OUT_0_0 (0x03804500, bit 22 with it enabled)
 */
static void viss_sl2_err_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    uint32_t status = n & 7, chan = n >> 4;
    uint32_t *w = ti_vpac_word(s, LSE_STATUS_ERROR);

    if (!level || !status || !w) {
        return;
    }
    if (n & 8) {
        /* VM_WR_ERR 14:8: channel 14:11, status 10:8 */
        *w = deposit32(*w, 8, 7, (chan & 0xf) << 3 | status);
        ti_vpac_event(s, EV_VISS, EV_LSE_SL2_WR_ERR);
    } else {
        /* VM_RD_ERR 4:0: channel 4:3, status 2:0 */
        *w = deposit32(*w, 0, 5, (chan & 0x3) << 3 | status);
        ti_vpac_event(s, EV_VISS, EV_LSE_SL2_RD_ERR);
    }
}

void ti_vpac_viss_realize(TIJ784S4VpacState *s)
{
    g_autofree char *name = g_strdup_printf("ti-j784s4-vpac%u-viss0",
                                            s->instance);

    qdev_init_gpio_in_named(DEVICE(s), viss_sl2_err_in,
                            TI_VPAC_VISS_SL2_ERR, 16 * 16);

    memory_region_init_io(&s->viss_iomem, OBJECT(s), &viss_ops, s, name,
                          VISS_SIZE);
    memory_region_add_subregion_overlap(&s->iomem, VISS_BASE,
                                        &s->viss_iomem, 1);
}

const VMStateDescription vmstate_ti_vpac_viss = {
    .name = "ti-j784s4-vpac/viss",
    .version_id = 4,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(viss_track, TIJ784S4VpacState),
        VMSTATE_UINT32_V(viss_h3a_key, TIJ784S4VpacState, 2),
        VMSTATE_UINT32_V(viss_hist_hw, TIJ784S4VpacState, 3),
        VMSTATE_UINT32_ARRAY_V(viss_hist_bank, TIJ784S4VpacState,
                               TI_VPAC_VISS_HIST_WORDS, 3),
        VMSTATE_UINT32_V(viss_xy_halt, TIJ784S4VpacState, 4),
        VMSTATE_END_OF_LIST()
    },
};
