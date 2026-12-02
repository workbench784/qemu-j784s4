/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 VPAC LDC0 (lens distortion correction, TRM SPRUJ52E 6.7.4):
 * the sub-block's behaviour on top of the VPAC register file
 * (ti-j784s4-vpac.c, sheet 248_VPAC0 rows LDC0_S_VBUSP_*).
 *
 * Modelled:
 * - DEBUG_CTRL.CFG_MEMACC_SEL: the private mesh, luma and chroma memories
 *   are ping/pong pairs at one address range; the bit selects the bank the
 *   VBUSP port reads and writes (the other bank keeps its data).
 * - DEBUG_STATUS: PROC_STATUS 0 and CTRL_STATE not idle while a frame runs,
 *   back to 0x01000000 at its end.
 * - Input block bounds (TRM 6.7.4.2.9.1) of every output block of the frame
 *   (COMPUTE_FRSZ from INITXY in OBW x OBH blocks, or the 3x3 regions of
 *   REGMODE_EN with REGION_CTRL_j ENABLE and REGION_OUT_BLKSZ_j) through
 *   the affine and perspective transform (6.7.4.2.5-6) and, with LDMAPEN,
 *   the mesh offset table read from memory (6.7.4.2.7: MESH_BASE,
 *   MESH_OFST, MESH_FRSZ, MESHTABLE_CFG.M, bilinear offsets): ERR_STATUS
 *   INT_SZOVF, P_IBLK_MEMOVF (an input block side over 1023 or more than a
 *   bank of the private memory, PRIVATE_MEMSIZE), IFRAME_OUTB (a corner
 *   outside INPUT_FRSZ or the mesh frame), M_IBLK_MEMOVF (the mesh block
 *   over a bank of the mesh memory, or with the mesh an input block side
 *   over 1010), P_IBLK_OUTB (a pixel of the block outside the corners'
 *   bound plus PIXPAD, mesh only), M_IBLK_OUTB,
 *   PIXMEMOVF_BLK, MESHMEMOVF_BLK, OUTOFBOUND_BLK and their INTD events
 *   (group 1).
 * - FR_PDFTCH / FR_MDFTCH: cleared when a frame starts, the input-block and
 *   mesh-block bytes the frame fetched at its end.
 * - VBUSMR_ERR: a fetch (mesh rows; first and last byte of each luma and
 *   chroma input block row range) that the SoC answers with an error: the
 *   RSTATUS (TRM Table 6-170, 1 addressing, 2 protection: a firewall
 *   refused it, 4 data error) and
 *   INTD event VBUSM_RD_ERR.
 * - LDC LSE: STATUS_IDLE_MODE (write port and output channels 0-3 with
 *   DST_BUF_BA_j.ENABLE active while LDC runs a frame), STATUS_ERROR
 *   VM_WR_ERR from the named GPIO input "ldc-sl2-err" and INTD event
 *   SL2_WR_ERR, DST_BUF_CFG_1/_3 CH_DISABLED while channel 0/2 has
 *   YUV422_OUT_EN.
 *
 * Not modelled (no pixel is read or written): the output pixels, LUTs,
 * the hybrid addressing (HYBD_*; fetches take the linear address), the
 * FSM sub-states of DEBUG_STATUS, the LSE's SL2 and its PSA signatures.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <math.h>
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "qom/object.h"
#include "ti-j784s4-vpac-ldc.h"
#include "ti-j784s4-vpac-viss.h"

#define LDC_PRIVATE_MEMSIZE     0x020004
#define LDC_CTRL                0x020008
#define   CTRL_LDMAPEN          BIT(1)
#define   CTRL_PWARPEN          BIT(9)
#define   CTRL_IP_CIRCEN        BIT(11)
#define   CTRL_REGMODE_EN       BIT(14)
#define   CTRL_CH_CHANCTRL_EN   BIT(16)
#define LDC_CFG                 0x02000c
#define   CFG_YINT_TYP          BIT(6)
#define LDC_MESHTABLE_CFG       0x020010
#define LDC_MESH_FRSZ           0x020014
#define LDC_COMPUTE_FRSZ        0x020018
#define LDC_INITXY              0x02001c
#define LDC_INPUT_FRSZ          0x020020
#define LDC_OUT_BLKSZ           0x020024
#define LDC_AFF_AB              0x020028
#define LDC_AFF_CD              0x02002c
#define LDC_AFF_EF              0x020030
#define LDC_PWARP_GH            0x020034
#define LDC_MESH_BASE_H         0x020038
#define LDC_MESH_BASE_L         0x02003c
#define LDC_MESH_OFST           0x020040
#define LDC_RD_BASE_H           0x020044
#define LDC_RD_BASE_L           0x020048
#define LDC_RD_420C_BASE_H      0x02004c
#define LDC_RD_420C_BASE_L      0x020050
#define LDC_RD_OFST             0x020054
#define LDC_CH_RD_OFST          0x020058
#define LDC_IBUF_PIX_START      0x020068
#define LDC_REGN_W12_SZ         0x0200e0
#define LDC_REGN_W3_SZ          0x0200e4
#define LDC_REGN_H12_SZ         0x0200e8
#define LDC_REGN_H3_SZ          0x0200ec
#define LDC_REGION_CTRL(j)      (0x020100 + (j) * 8)
#define LDC_REGION_OUT_BLKSZ(j) (0x020104 + (j) * 8)
#define LDC_ERR_STATUS          0x020200
#define   ERR_P_IBLK_OUTB       BIT(0)
#define   ERR_M_IBLK_OUTB       BIT(1)
#define   ERR_IFRAME_OUTB       BIT(2)
#define   ERR_P_IBLK_MEMOVF     BIT(3)
#define   ERR_M_IBLK_MEMOVF     BIT(4)
#define   ERR_INT_SZOVF         BIT(5)
#define LDC_DEBUG_STATUS        0x020208
#define   DBG_PROC_STATUS       BIT(24)
#define   DBG_STATE_WAIT_PROC   9
#define LDC_FR_PDFTCH           0x02020c
#define LDC_FR_MDFTCH           0x020210
#define LDC_PIXMEMOVF_BLK       0x020214
#define LDC_MESHMEMOVF_BLK      0x020218
#define LDC_OUTOFBOUND_BLK      0x02021c

#define LDC_LSE_STATUS_ERROR    0x020404
#define LDC_LSE_IDLE_MODE       0x020408
#define   IDLE_VM_WR_PORT       BIT(1)
#define   IDLE_LSE_OUT_CHAN(j)  BIT(12 + (j))
#define LDC_LSE_DST_BUF_CFG(j)  (0x020450 + (j) * 0x10)
#define   DST_YUV422_OUT_EN     BIT(28)
#define   DST_CH_DISABLED       BIT(31)
#define LDC_LSE_DST_BUF_BA(j)   (0x02045c + (j) * 0x10)
#define   DST_BUF_ENABLE        BIT(31)
/* LSE_OUT_CHAN has 4 bits: output channels 0-3 (luma, chroma, dual Y, C) */
#define LDC_LSE_NUM_OUT         4

#define LDC_HWA                 2
#define LDC_EV_GROUP            1

#define LDC_MESH_RAM            0x022000
#define LDC_MESH_RAM_WORDS      1280
#define LDC_Y_RAM               0x028000
#define LDC_CBCR_RAM            0x030000
#define LDC_YC_RAM_WORDS        7168

QEMU_BUILD_BUG_ON(TI_VPAC_LDC_PONG_WORDS !=
                  LDC_MESH_RAM_WORDS + 2 * LDC_YC_RAM_WORDS);

/* the largest input block side, either direction (TRM 6.7.4.3.5 item 3) */
#define LDC_IBLK_MAX            1023
/* the same with the mesh, for MESH_IBLK_MEMOVF (TRM 6.7.4.2.4.1.8) */
#define LDC_MESH_IBLK_MAX       1010
/* U16Q3 intermediates of the transform (TRM 6.7.4.2.4.1.4) */
#define LDC_U16Q3_MAX           8192.0

#define LREG(off) (*ti_vpac_reg(s, (off)))

/* ---- ping/pong private memories ------------------------------------- */

static void ldc_swap_bank(TIJ784S4VpacState *s, hwaddr base, unsigned n,
                          uint32_t *pong)
{
    for (unsigned j = 0; j < n; j++) {
        uint32_t *w = ti_vpac_reg(s, base + j * 4);
        uint32_t t = *w;

        *w = pong[j];
        pong[j] = t;
    }
}

/*
 * The register file holds the bank CFG_MEMACC_SEL selects, ldc_pong[] the
 * other: a change of the bit swaps them.
 */
static void ldc_memacc_sel(TIJ784S4VpacState *s)
{
    uint32_t *p = s->ldc_pong;

    ldc_swap_bank(s, LDC_MESH_RAM, LDC_MESH_RAM_WORDS, p);
    p += LDC_MESH_RAM_WORDS;
    ldc_swap_bank(s, LDC_Y_RAM, LDC_YC_RAM_WORDS, p);
    p += LDC_YC_RAM_WORDS;
    ldc_swap_bank(s, LDC_CBCR_RAM, LDC_YC_RAM_WORDS, p);
}

/* ---- LSE ---------------------------------------------------------------- */

/* DST_BUF_CFG_j.CH_DISABLED of the chroma channel of luma channel @j */
static void ldc_lse_yuv422(TIJ784S4VpacState *s, int j)
{
    /* HW-VERIFY(vpac-ldc): the YUV422-capable luma output channels of the LDC LSE are 0 (luma) and 2 (dual-output luma), each interleaving the next channel (1, 3), which then reads CH_DISABLED 1; TI: sheet 248 DST_BUF_CFG_j YUV422_OUT_EN "associated chroma data output channel" and CH_DISABLED, TRM 6.7.4.2.12 / 6.7.4.2.16 name channels 0/2 luma and 1/3 chroma, the pairing itself is silent (the VISS LSE model takes the same, ti-j784s4-vpac-viss.c); check: on an EVM write 0x10000000 to DST_BUF_CFG_0 (0x03820450) and read DST_BUF_CFG_1 (0x03820460) bit 31: 1 means the model is right */
    if (LREG(LDC_LSE_DST_BUF_CFG(j)) & DST_YUV422_OUT_EN) {
        LREG(LDC_LSE_DST_BUF_CFG(j + 1)) |= DST_CH_DISABLED;
    } else {
        LREG(LDC_LSE_DST_BUF_CFG(j + 1)) &= ~DST_CH_DISABLED;
    }
}

uint32_t ti_vpac_ldc_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v)
{
    if (off == LDC_LSE_IDLE_MODE) {
        /* HW-VERIFY(vpac-ldc): LDC LSE STATUS_IDLE_MODE reads ACTIVE for the write port and each output channel 0-3 with DST_BUF_BA_j.ENABLE from PIPE_EN of the LDC's pipeline (LDC_EN set) until its end of frame, and IDLE while LDC is gated (VPAC ENABLE.LDC0 clear) or the frame is over; TI: sheet 248 STATUS_IDLE_MODE "0: IDLE 1: ACTIVE" with LSE_OUT_CHAN[3:0], whether the port drops to idle between blocks is silent (the NF LSE model takes the same, ti-j784s4-vpac-nf.c.inc); check: on an EVM read 0x03820408 while a PDK vhwa_ldc_test frame of 1920x1080 with luma and chroma output runs and after it: 0x3002 during, 0 after means the model is right */
        v = 0;
        if (ti_vpac_hwa_busy(s, LDC_HWA)) {
            for (int j = 0; j < LDC_LSE_NUM_OUT; j++) {
                if (LREG(LDC_LSE_DST_BUF_BA(j)) & DST_BUF_ENABLE) {
                    v |= IDLE_VM_WR_PORT | IDLE_LSE_OUT_CHAN(j);
                }
            }
        }
    }
    return v;
}

/*
 * HW-VERIFY(vpac-ldc): an SL2 write error response neither stops nor ends the LDC frame (it still completes through the HTS); a later error overwrites the kept channel and status, a status of 0 changes nothing; TI: TRM 6.7.4.2.4.1.6 "whenever the LDC SL2 Output VBUSM Interface write status is something other than 0" and sheet 248 STATUS_ERROR VM_WR_ERR "Last Write Error Status [14:11] Write Channel Number [10:8] VBUSM write error status", what the LSE does with the failed write is silent; check: on an EVM point LDC LSE DST_BUF_BA_0 (0x0382045C) outside the SL2 size, run a PDK vhwa_ldc_test frame and read 0x03820404 and STATUS_REG_LEVEL_VPAC_OUT_0_1 (0x03804504) bit 7 with it enabled
 */
static void ldc_sl2_err_in(void *opaque, int n, int level)
{
    TIJ784S4VpacState *s = opaque;
    uint32_t status = n & 7;

    if (!level || !status) {
        return;
    }
    LREG(LDC_LSE_STATUS_ERROR) = deposit32(LREG(LDC_LSE_STATUS_ERROR), 8, 7,
                                           n & 0x7f);
    ti_vpac_event(s, LDC_EV_GROUP, TI_LDC_EV_SL2_WR_ERR);
}

void ti_vpac_ldc_realize(TIJ784S4VpacState *s)
{
    qdev_init_gpio_in_named(DEVICE(s), ldc_sl2_err_in, TI_VPAC_LDC_SL2_ERR,
                            TI_VPAC_LDC_SL2_ERR_LINES);
}

void ti_vpac_ldc_write(TIJ784S4VpacState *s, hwaddr off, uint32_t old,
                       uint32_t nv)
{
    if (off == TI_LDC_DEBUG_CTRL && ((old ^ nv) & BIT(0))) {
        ldc_memacc_sel(s);
    }
    if (off == LDC_LSE_DST_BUF_CFG(0) || off == LDC_LSE_DST_BUF_CFG(2)) {
        ldc_lse_yuv422(s, (off - LDC_LSE_DST_BUF_CFG(0)) / 0x10);
    }
}

void ti_vpac_ldc_reset(TIJ784S4VpacState *s)
{
    memset(s->ldc_pong, 0, sizeof(s->ldc_pong));
}

/* ---- frame ------------------------------------------------------------ */

void ti_vpac_ldc_start(TIJ784S4VpacState *s)
{
    /* HW-VERIFY(vpac-ldc): while a frame runs DEBUG_STATUS reads PROC_STATUS 0, CTRL_STATE 9 (STATE_WAIT_PROCESS_DONE) and both fetch FSMs idle, and 0x01000000 again at the frame's end; TI: sheet 248 DEBUG_STATUS names the states, which one a running frame shows between blocks is silent; check: on an EVM read 0x03820208 while a PDK vhwa_ldc_test frame runs and after it */
    LREG(LDC_DEBUG_STATUS) = DBG_STATE_WAIT_PROC;
    /* TI: sheet 248 FR_PDFTCH / FR_MDFTCH: zeroed as each frame starts */
    LREG(LDC_FR_PDFTCH) = 0;
    LREG(LDC_FR_MDFTCH) = 0;
}

typedef struct LdcXform {
    double a, b, c, d, e, f, g, h;
    bool pwarp;
} LdcXform;

/* One input plane in memory (luma or chroma) */
typedef struct LdcPlane {
    bool on;
    uint64_t base;
    uint32_t ofst;              /* line offset, bytes */
    uint32_t mod;               /* circular buffer lines, 0: linear */
    unsigned bpp_num, bpp_den;  /* bytes per luma column */
    unsigned ydiv;              /* 2: half the luma lines (YUV420) */
} LdcPlane;

/* The mesh entries of one mesh block, x0..x1 x y0..y1 (inclusive) */
typedef struct LdcMeshBlk {
    int x0, y0, x1, y1;
    uint32_t *ent;
} LdcMeshBlk;

typedef struct LdcFrame {
    LdcXform t;
    int in_w, in_h;
    int hwpad;
    unsigned bpp_num, bpp_den;  /* bytes per pixel in the private memory */
    unsigned bank_bytes;
    uint32_t err;
    bool memovf_seen, mmemovf_seen, outb_seen;
    /* LDMAPEN: the mesh offset table */
    bool mesh;
    unsigned m;                 /* MESHTABLE_CFG.M */
    int mesh_w, mesh_h;         /* MESH_FRSZ */
    uint64_t mesh_base;
    uint32_t mesh_ofst;
    unsigned mesh_bank;
    /* fetches */
    LdcPlane plane[2];          /* luma, chroma */
    int ibuf_x, ibuf_y;         /* IBUF_PIX_START */
    uint64_t pbytes, mbytes;
    unsigned rstatus;           /* the last failing fetch's RSTATUS */
    MemTxAttrs attrs;           /* LDC0_M_MST's attributes */
    Object *fwl;                /* the SoC firewalls, or NULL */
    TIJ784S4VpacState *vpac;    /* its SoC path (ldc_read) */
} LdcFrame;

/*
 * RSTATUS of a failed read (TRM Table 6-170): @fwl_blocked when a
 * firewall refused it (ti-j784s4-fwl answers MEMTX_ERROR, as any slave
 * error, so its "blocked" count tells the two apart).
 * HW-VERIFY(vpac-ldc): a firewall's refusal is RSTATUS 2 (protection) and a decode error 1 (addressing); TI: Table 6-170 names the codes (given in the MSC chapter, 6.7.5.3.2.2, and used by sheet 248 LDC VBUSMR_ERR "Last Error Status") without saying which bus response gives which; check: on an EVM block LDC0_M_MST (Priv-ID DCh) from MCU MSRAM with firewall 1050, run a PDK vhwa_ldc_test frame reading there and read ERR_STATUS (0x03820200) bits 10:8: 2 means the model is right
 */
static unsigned ldc_rstatus(MemTxResult r, bool fwl_blocked)
{
    if (r & MEMTX_DECODE_ERROR) {
        return 1;               /* addressing error */
    }
    if (fwl_blocked || (r & MEMTX_ACCESS_ERROR)) {
        return 2;               /* protection error */
    }
    return 4;                   /* data error */
}

static uint64_t ldc_fwl_blocked(LdcFrame *f)
{
    return f->fwl ? object_property_get_uint(f->fwl, "blocked", NULL) : 0;
}

/*
 * A VBUSM read of the LDC (TRM 6.7.4.2.20).
 * HW-VERIFY(vpac-ldc): a read the SoC answers with an error stores its RSTATUS in ERR_STATUS VBUSMR_ERR (the last one of the frame) and raises INTD event VBUSM_RD_ERR at the frame's end, and the frame still completes; TI: TRM 6.7.4.2.4.1.9 "whenever the LDC Read VBUSM Interface status is something other than 0" and sheet 248 VBUSMR_ERR "Last Error Status", Table 6-170 the codes, when the event fires and what the LDC does with the failed data are silent; check: on an EVM set RD_BASE_L (0x03820048) to 0x00001000 (a hole), run a PDK vhwa_ldc_test frame and read ERR_STATUS (0x03820200) bits 10:8: 1 means the model is right
 *
 * The read carries LDC0_M_MST's requester id (the "ldc-requester-id"
 * property; on the J784S4 machine its TI Route ID, VPAC0 2560 and VPAC1
 * 2570, appendix 008): CBASS_AC_NONSAFE0's ISC of the interface
 * (0x458C1C00 / 0x458C2800) gives it its Priv-ID, secure and priv bits
 * for the firewalls, and a decode error is captured by
 * CBASS_AC_NONSAFE0_ERR (hw/misc/ti-k3-cbass-isc.c).
 *
 * @chan is the read's chanid[1:0] (TRM 6.7.4.2.20: 0 mesh, 1 luma, 2
 * chroma). On the J784S4 machine the SoC's ldc_read carries it: the
 * CBASS_AC_NONSAFE0 QoS map of that channel (ATYPE, VIRTID, ORDERID) and,
 * for an intermediate address, a NAVSS PVU (ti-j784s4.c
 * j784s4_ldc_read()).
 */
static void ldc_fetch(LdcFrame *f, unsigned chan, uint64_t addr, void *buf,
                      unsigned len)
{
    uint64_t blocked = ldc_fwl_blocked(f);
    TIJ784S4VpacState *s = f->vpac;
    MemTxResult r = s && s->ldc_read ?
        s->ldc_read(s->ldc_read_opaque, s->instance, chan, addr, buf, len,
                    f->attrs) :
        dma_memory_read(&address_space_memory, addr, buf, len, f->attrs);

    if (r != MEMTX_OK) {
        f->rstatus = ldc_rstatus(r, ldc_fwl_blocked(f) != blocked);
    }
}

static uint32_t ldc_blk_xy(int x, int y)
{
    return deposit32(x & 0x1fff, 16, 13, y);
}

/*
 * Back-map output (x, y) (TRM 6.7.4.2.6 equations 3-7); false when an
 * intermediate leaves U16Q3, the result then clipped to it.
 */
static bool ldc_map(const LdcXform *t, int x, int y, double *hp, double *vp)
{
    double haff = t->a * x + t->b * y + t->c;
    double vaff = t->d * x + t->e * y + t->f;
    bool ok = fabs(haff) < LDC_U16Q3_MAX && fabs(vaff) < LDC_U16Q3_MAX;

    if (t->pwarp) {
        double z = MAX(0.0, t->g * x + t->h * y + 1.0);

        /* HW-VERIFY(vpac-ldc): a perspective divisor z of 0 counts as INT_SZOVF and the coordinate is clipped; TI: TRM 6.7.4.2.6 equation 5 clamps z at 0, the division by 0 is silent; check: on an EVM set PWARP_GH G so g*x+1 < 0 inside the frame and read ERR_STATUS bit 5 */
        if (z == 0.0) {
            ok = false;
            haff = haff < 0 ? -LDC_U16Q3_MAX : LDC_U16Q3_MAX;
            vaff = vaff < 0 ? -LDC_U16Q3_MAX : LDC_U16Q3_MAX;
        } else {
            haff /= z;
            vaff /= z;
        }
    }
    /* HW-VERIFY(vpac-ldc): INT_SZOVF fires when an affine or perspective intermediate reaches magnitude 8192 (13 integer bits of U16Q3 with a sign); TI: TRM 6.7.4.2.4.1.4 "goes above what hardware supports (U16Q3)", the sign handling is silent; check: on an EVM set AFF_CD C = 0x7FFF (4095.875) with AFF_AB A = 0x1FFF (1.999) at output x 4096 and read ERR_STATUS bit 5 */
    ok = ok && fabs(haff) < LDC_U16Q3_MAX && fabs(vaff) < LDC_U16Q3_MAX;
    *hp = MIN(MAX(haff, -LDC_U16Q3_MAX), LDC_U16Q3_MAX - 0.125);
    *vp = MIN(MAX(vaff, -LDC_U16Q3_MAX), LDC_U16Q3_MAX - 0.125);
    return ok;
}

/*
 * The mesh grid cell of a perspective-mapped coordinate (TRM 6.7.4.2.7
 * equations 8-12): Q3 coordinate clipped to the mesh frame, cell index and
 * fraction. Returns false when the coordinate was outside the mesh frame.
 */
static bool ldc_mesh_cell(const LdcFrame *f, double hp, double vp, int *ix,
                          int *iy, int *fx, int *fy)
{
    int sh = 3 + f->m;
    int64_t xo = (int64_t)floor(hp * 8), yo = (int64_t)floor(vp * 8);
    int64_t xc = MIN(MAX(xo, 0), 8 * (int64_t)f->mesh_w - 1);
    int64_t yc = MIN(MAX(yo, 0), 8 * (int64_t)f->mesh_h - 1);

    *ix = xc >> sh;
    *iy = yc >> sh;
    *fx = xc & ((1 << sh) - 1);
    *fy = yc & ((1 << sh) - 1);
    return xc == xo && yc == yo;
}

static uint32_t ldc_mesh_ent(const LdcMeshBlk *b, int x, int y)
{
    return b->ent[(y - b->y0) * (b->x1 - b->x0 + 1) + (x - b->x0)];
}

/*
 * The mesh offset at (hp, vp) from the fetched mesh block (equations
 * 13-14 and the bilinear interpolation of 6.7.4.2.7): false when the
 * coordinate needed mesh data outside the block (MESH_IBLK_OUTOFBOUND),
 * then clipped to it.
 * HW-VERIFY(vpac-ldc): a mesh table entry holds delta(x) in bits 15:0 and delta(y) in bits 31:16, each S16Q3 input pixels, and the input coordinate is the perspective-mapped one plus the bilinearly interpolated delta; TI: TRM 6.7.4.2.7.1 "delta(x) and delta(y) offsets interleaved", 6.7.4.2.9.1 "applying back mapping on previously calculated perspective warp corner pixel co-ordinates", the bit order and the interpolation's rounding are silent; check: on an EVM give a one-cell mesh delta(x) = +64.0 (0x0200) everywhere on a 64-wide input with an identity transform: ERR_STATUS bit 2 (IFRAME_OUTB) set means the model is right
 */
static bool ldc_mesh_off(const LdcFrame *f, const LdcMeshBlk *b, double hp,
                         double vp, double *dx, double *dy)
{
    int ix, iy, fx, fy;
    int sz = 1 << (3 + f->m);
    bool in;
    double w[4], ox = 0, oy = 0;
    uint32_t e[4];

    ldc_mesh_cell(f, hp, vp, &ix, &iy, &fx, &fy);
    in = ix >= b->x0 && ix <= b->x1 - 1 && iy >= b->y0 && iy <= b->y1 - 1;
    ix = MIN(MAX(ix, b->x0), b->x1 - 1);
    iy = MIN(MAX(iy, b->y0), b->y1 - 1);
    e[0] = ldc_mesh_ent(b, ix, iy);
    e[1] = ldc_mesh_ent(b, ix + 1, iy);
    e[2] = ldc_mesh_ent(b, ix, iy + 1);
    e[3] = ldc_mesh_ent(b, ix + 1, iy + 1);
    w[0] = (double)(sz - fx) * (sz - fy);
    w[1] = (double)fx * (sz - fy);
    w[2] = (double)(sz - fx) * fy;
    w[3] = (double)fx * fy;
    for (int k = 0; k < 4; k++) {
        ox += w[k] * (int16_t)extract32(e[k], 0, 16);
        oy += w[k] * (int16_t)extract32(e[k], 16, 16);
    }
    *dx = ox / ((double)sz * sz) / 8.0;
    *dy = oy / ((double)sz * sz) / 8.0;
    return in;
}

/*
 * The mesh block of an output block: the grid points around its corners'
 * cells, fetched into the private mesh memory.
 * HW-VERIFY(vpac-ldc): the mesh block spans the cells of the four perspective-mapped corners plus one grid point right and below (the bilinear neighbours), a row takes its bytes from the 16-byte word holding the first entry to the one holding the last, the block must fit one bank (half of PRIVATE_MEMSIZE MESH, 5 KB) or M_IBLK_MEMOVF fires (then the model reads no mesh and takes offsets of 0), and FR_MDFTCH adds the fetched bytes of every block; TI: TRM 6.7.4.2.4.1.8 "Mesh block internal storage requirement is more than internal Mesh memory", 6.7.4.2.7 equations 13-14 "previously fetched mesh block boundaries", the block's extent and the "either side of input block size goes above 1010" rule are not explained; check: on an EVM with MESHTABLE_CFG.M = 0 grow OBW x OBH under an identity transform with LDMAPEN and find the first size that sets ERR_STATUS bit 4, and read FR_MDFTCH (0x03820210) after a clean frame
 */
static void ldc_mesh_memovf(TIJ784S4VpacState *s, LdcFrame *f, int x0, int y0)
{
    f->err |= ERR_M_IBLK_MEMOVF;
    if (!f->mmemovf_seen) {
        f->mmemovf_seen = true;
        LREG(LDC_MESHMEMOVF_BLK) = ldc_blk_xy(x0, y0);
    }
}

static bool ldc_mesh_fetch(TIJ784S4VpacState *s, LdcFrame *f, LdcMeshBlk *b,
                           const double *hx, const double *vy, int x0,
                           int y0)
{
    int w, h;
    uint64_t row;

    b->x0 = b->y0 = INT_MAX;
    b->x1 = b->y1 = INT_MIN;
    for (int k = 0; k < 4; k++) {
        int ix, iy, fx, fy;

        if (!ldc_mesh_cell(f, hx[k], vy[k], &ix, &iy, &fx, &fy)) {
            /* HW-VERIFY(vpac-ldc): a perspective-mapped corner outside the mesh frame (0..W-1 x 0..H-1 of MESH_FRSZ) raises IFR_OUTOFBOUND and is clipped to it; TI: sheet 248 ERR_STATUS IFRAME_OUTB: the mesh or input pixel data needed lies outside the valid frame, TRM 6.7.4.2.7 equations 8-9 clip; check: on an EVM with LDMAPEN, a zero mesh and MESH_FRSZ half the output width, run a frame and read ERR_STATUS bit 2 */
            f->err |= ERR_IFRAME_OUTB;
        }
        b->x0 = MIN(b->x0, ix);
        b->y0 = MIN(b->y0, iy);
        b->x1 = MAX(b->x1, ix + 1);
        b->y1 = MAX(b->y1, iy + 1);
    }
    w = b->x1 - b->x0 + 1;
    h = b->y1 - b->y0 + 1;
    row = ROUND_UP((uint64_t)(b->x1 + 1) * 4, 16) -
          ROUND_DOWN((uint64_t)b->x0 * 4, 16);
    if (row * h > f->mesh_bank) {
        ldc_mesh_memovf(s, f, x0, y0);
        return false;
    }
    f->mbytes += row * h;
    b->ent = g_new0(uint32_t, w * h);
    for (int r = 0; r < h; r++) {
        ldc_fetch(f, TI_VPAC_LDC_CHAN_MESH,
                  f->mesh_base + (uint64_t)(b->y0 + r) * f->mesh_ofst +
                  (uint64_t)b->x0 * 4, &b->ent[r * w], w * 4);
        for (int c = 0; c < w; c++) {
            b->ent[r * w + c] = le32_to_cpu(b->ent[r * w + c]);
        }
    }
    return true;
}

/* Input coordinate of output (x, y): transform, then the mesh offset */
static void ldc_back_map(LdcFrame *f, const LdcMeshBlk *b, int x, int y,
                         double *xi, double *yi, bool *sz_ok, bool *m_in)
{
    double hp, vp, dx = 0, dy = 0;

    *sz_ok = ldc_map(&f->t, x, y, &hp, &vp);
    *m_in = true;
    if (b && b->ent) {
        *m_in = ldc_mesh_off(f, b, hp, vp, &dx, &dy);
    }
    *xi = hp + dx;
    *yi = vp + dy;
}

/*
 * The fetch of an input block's rows (6.7.4.2.20): the bytes it counts in
 * FR_PDFTCH and a read of its first and last byte in each plane.
 * HW-VERIFY(vpac-ldc): LDC fetches each input block (the corners' bound with its pads, clipped to INPUT_FRSZ and taken from IBUF_PIX_START) row by row from RD_BASE (luma; YUV422 UYVY, Y-only, YUV420, YUV422 SP, Y1_Y2, Y1_Y2Y3) and RD_420C_BASE (chroma; YUV420 and UV-only on half the lines, YUV422 SP and Y1_Y2 on every line, Y1_Y2Y3 twice the bytes) at the RD_OFST (CH_RD_OFST with CH_CHANCTRL_EN) line offset, a circular buffer of MOD lines with IP_CIRCEN, each row from the 16-byte word holding its first byte to the one holding its last, and FR_PDFTCH adds those bytes of every block; TI: TRM 6.7.4.2.9.1 the bound, 6.7.4.2.20-21 the read interface and the partial frame, sheet 248 FR_PDFTCH "Pixel bytes fetched by VBUSM Read Interface", the row layout of each mode and whether overlapping blocks are fetched again are silent; check: on an EVM run a 64x32 identity frame of 8-bit YUV420 with OBW 16 x OBH 8, PIXPAD 0 and read FR_PDFTCH (0x0382020C)
 */
static void ldc_fetch_block(LdcFrame *f, int ibx0, int iby0, int ibx1,
                            int iby1)
{
    int cx0 = MAX(ibx0, f->ibuf_x), cx1 = MIN(ibx1, f->in_w - 1);
    int cy0 = MAX(iby0, f->ibuf_y), cy1 = MIN(iby1, f->in_h - 1);

    if (cx0 > cx1 || cy0 > cy1) {
        return;
    }
    for (int k = 0; k < 2; k++) {
        const LdcPlane *p = &f->plane[k];
        uint64_t b0, b1, row;
        int r0, r1;
        uint8_t byte;
        unsigned chan = k ? TI_VPAC_LDC_CHAN_CHROMA : TI_VPAC_LDC_CHAN_LUMA;

        if (!p->on) {
            continue;
        }
        b0 = (uint64_t)(cx0 - f->ibuf_x) * p->bpp_num / p->bpp_den;
        b1 = ((uint64_t)(cx1 - f->ibuf_x + 1) * p->bpp_num + p->bpp_den - 1) /
             p->bpp_den;
        row = ROUND_UP(b1, 16) - ROUND_DOWN(b0, 16);
        r0 = (cy0 - f->ibuf_y) / p->ydiv;
        r1 = (cy1 - f->ibuf_y) / p->ydiv;
        f->pbytes += row * (r1 - r0 + 1);
        if (p->mod) {
            r0 %= p->mod;
            r1 %= p->mod;
        }
        ldc_fetch(f, chan, p->base + (uint64_t)r0 * p->ofst + b0, &byte, 1);
        ldc_fetch(f, chan, p->base + (uint64_t)r1 * p->ofst + b1 - 1, &byte,
                  1);
    }
}

/* One output block (x0, y0)-(x1, y1) with its PIXPAD */
static void ldc_block(TIJ784S4VpacState *s, LdcFrame *f, int x0, int y0,
                      int x1, int y1, int pixpad)
{
    /* corner1 upper-left, corner2 upper-right, 3 lower-left, 4 lower-right */
    const int cx[4] = { x0, x1, x0, x1 };
    const int cy[4] = { y0, y0, y1, y1 };
    double hx[4], vy[4];
    int tx[4], ty[4];
    int pad = f->hwpad + pixpad;
    int ibx0, ibx1, iby0, iby1, w, h, tx0, tx1, ty0, ty1;
    uint64_t bytes;
    LdcMeshBlk mb = {};
    bool use_mesh = false;

    for (int k = 0; k < 4; k++) {
        if (!ldc_map(&f->t, cx[k], cy[k], &hx[k], &vy[k])) {
            f->err |= ERR_INT_SZOVF;
        }
    }
    if (f->mesh) {
        use_mesh = ldc_mesh_fetch(s, f, &mb, hx, vy, x0, y0);
    }
    for (int k = 0; k < 4; k++) {
        double dx = 0, dy = 0;

        if (use_mesh) {
            ldc_mesh_off(f, &mb, hx[k], vy[k], &dx, &dy);
        }
        hx[k] += dx;
        vy[k] += dy;
        /* HW-VERIFY(vpac-ldc): a back-mapped corner outside 0..W-1 x 0..H-1 of INPUT_FRSZ raises IFR_OUTOFBOUND; TI: TRM 6.7.4.2.4.1.3 "back mapped input pixel co-ordinate goes out of valid input frame boundary", whether the interpolation neighbours count is silent; check: on an EVM run an identity frame with AFF_CD C = 8 (1.0) on an input as wide as the output and read ERR_STATUS bit 2 */
        if (hx[k] < 0 || vy[k] < 0 || hx[k] > f->in_w - 1 ||
            vy[k] > f->in_h - 1) {
            f->err |= ERR_IFRAME_OUTB;
        }
        tx[k] = (int)floor(hx[k]);
        ty[k] = (int)floor(vy[k]);
    }
    /*
     * TRM 6.7.4.2.9.1: the bounding box of the truncated corners plus the
     * pads.
     * HW-VERIFY(vpac-ldc): the box spans all four corners (TI's rule takes the left edge from corners 1/3, the right from 2/4, top from 1/2, bottom from 3/4, the same for any mapping that keeps orientation); TI: TRM 6.7.4.2.9.1 silent for a mirrored or 90-degree rotated mapping; check: on an EVM run a horizontal flip (AFF_AB A = 0xF000) with an OBW that just fits and read ERR_STATUS bit 3
     */
    tx0 = MIN(MIN(tx[0], tx[1]), MIN(tx[2], tx[3]));
    tx1 = MAX(MAX(tx[0], tx[1]), MAX(tx[2], tx[3]));
    ty0 = MIN(MIN(ty[0], ty[1]), MIN(ty[2], ty[3]));
    ty1 = MAX(MAX(ty[0], ty[1]), MAX(ty[2], ty[3]));
    ibx0 = tx0 - pad;
    ibx1 = tx1 + pad;
    iby0 = ty0 - pad;
    iby1 = ty1 + pad;
    w = ibx1 - ibx0 + 1;
    h = iby1 - iby0 + 1;
    /* HW-VERIFY(vpac-ldc): an input block row takes its pixel bytes rounded up to 16 (the 128-bit memory word) in one bank (half of PRIVATE_MEMSIZE) of the private memory; TI: TRM 6.7.4.2.18 and 6.7.4.2.4.1.7 "storage requirement is more than internal pixel memory", the storage layout is silent; check: on an EVM grow OBW in steps of 8 with an identity transform and 8-bit luma and find the first OBW that sets ERR_STATUS bit 3 */
    bytes = (uint64_t)ROUND_UP((w * f->bpp_num + f->bpp_den - 1) /
                               f->bpp_den, 16) * h;
    if (w > LDC_IBLK_MAX || h > LDC_IBLK_MAX || bytes > f->bank_bytes) {
        f->err |= ERR_P_IBLK_MEMOVF;
        if (!f->memovf_seen) {
            f->memovf_seen = true;
            LREG(LDC_PIXMEMOVF_BLK) = ldc_blk_xy(x0, y0);
        }
    }
    /* HW-VERIFY(vpac-ldc): with LDMAPEN an input block (the IBX / IBY block of 6.7.4.2.9.1, pads included) wider or higher than 1010 raises MESH_IBLK_MEMOVF (ERR_STATUS M_IBLK_MEMOVF, MESHMEMOVF_BLK the first such block of the frame) whatever the mesh block's bytes, the mesh is still read and the frame completes, and without LDMAPEN the rule does not apply; TI: TRM 6.7.4.2.4.1.8 "or either side of input block size goes above 1010" and 6.7.4.3.5 item 3 "either PIX_IBLK_MEMOVF or MESH_IBLK_MEMOVF", which block the side is measured on (the pixel input block or the mesh block) and why 1010 are silent; check: on an EVM with LDMAPEN, a zero mesh, AFF_AB A = 0x4100 (4.0625), OBW 248 and OBH 2 run one block with PIXPAD 1 (input block 1010 wide) and with PIXPAD 2 (1012) and read ERR_STATUS bit 4 and MESHMEMOVF_BLK (0x03820218) */
    if (f->mesh && (w > LDC_MESH_IBLK_MAX || h > LDC_MESH_IBLK_MAX)) {
        ldc_mesh_memovf(s, f, x0, y0);
    }
    ldc_fetch_block(f, ibx0, iby0, ibx1, iby1);

    /*
     * With the mesh, the pixels between the corners can leave the corners'
     * bound (6.7.4.2.4.1.1-2); an affine or perspective map keeps them
     * inside it.
     * HW-VERIFY(vpac-ldc): the bound is checked on every pixel of the output block, a pixel whose truncated input coordinate is more than PIXPAD outside the truncated corners' bound sets P_IBLK_OUTB and, the first in the frame, OUTOFBOUND_BLK, and one whose mesh cell lies outside the fetched mesh block sets M_IBLK_OUTB; TI: TRM 6.7.4.2.4.1.1-2: a non-corner pixel of the block back-mapped outside the input bounding box computed beforehand is an error, the first of each frame recorded; sheet 248 OUTOFBOUND_BLK: the first output block where PIX_PAD falls short; 6.7.4.2.9.1: every output pixel of the OBW x OBH block; whether the allowed margin is PIXPAD alone or with HwPad is silent; check: on an EVM with LDMAPEN, PIXPAD 0 and a barrel mesh (delta(x) growing towards the middle of each block row), run a frame and read ERR_STATUS bit 0 and OUTOFBOUND_BLK (0x0382021C), then again with PIXPAD 4
     */
    if (use_mesh) {
        for (int i = 0; i < (x1 - x0 + 1) * (y1 - y0 + 1); i++) {
            int x = x0 + i % (x1 - x0 + 1), y = y0 + i / (x1 - x0 + 1);
            double xi, yi;
            bool sz_ok, m_in;
            int ti, tj;

            ldc_back_map(f, &mb, x, y, &xi, &yi, &sz_ok, &m_in);
            if (!m_in) {
                f->err |= ERR_M_IBLK_OUTB;
            }
            ti = (int)floor(xi);
            tj = (int)floor(yi);
            if (ti < tx0 - pixpad || ti > tx1 + pixpad ||
                tj < ty0 - pixpad || tj > ty1 + pixpad) {
                f->err |= ERR_P_IBLK_OUTB;
                if (!f->outb_seen) {
                    f->outb_seen = true;
                    LREG(LDC_OUTOFBOUND_BLK) = ldc_blk_xy(x0, y0);
                }
            }
        }
    }
    g_free(mb.ent);
}

/* The OBW x OBH blocks of one region, raster order */
static void ldc_region(TIJ784S4VpacState *s, LdcFrame *f, int rx, int ry,
                       int rw, int rh, uint32_t blksz)
{
    int obw = extract32(blksz, 0, 8);
    int obh = extract32(blksz, 8, 8);
    int pixpad = extract32(blksz, 16, 4);

    if (rw <= 0 || rh <= 0) {
        return;
    }
    if (!obw || !obh) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: LDC output block "
                      "%dx%d: OBW and OBH must be > 0\n", s->instance, obw,
                      obh);
        return;
    }
    if ((obw & 7) || (obh & 1)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: LDC output block "
                      "%dx%d: OBW must be a multiple of 8, OBH even\n",
                      s->instance, obw, obh);
    }
    /* HW-VERIFY(vpac-ldc): the last block of a row or column is cut at the region's edge; TI: TRM 6.7.4.2.9.1 silent on a frame width that is not a multiple of OBW; check: on an EVM run a frame of width 8 * n + 8 with OBW 16 and compare PIXMEMOVF_BLK of an overflowing last block */
    for (int y0 = ry; y0 < ry + rh; y0 += obh) {
        for (int x0 = rx; x0 < rx + rw; x0 += obw) {
            ldc_block(s, f, x0, y0, MIN(x0 + obw, rx + rw) - 1,
                      MIN(y0 + obh, ry + rh) - 1, pixpad);
        }
    }
}

static double ldc_s16(uint32_t v, int shift, int frac)
{
    return (int16_t)extract32(v, shift, 16) / (double)(1u << frac);
}

/* The input planes in memory for IP_DATAMODE @mode (see ldc_fetch_block) */
static void ldc_planes(TIJ784S4VpacState *s, LdcFrame *f, uint32_t ctrl,
                       unsigned mode)
{
    bool chctl = ctrl & CTRL_CH_CHANCTRL_EN;
    uint32_t rd = LREG(LDC_RD_OFST);
    uint32_t chrd = chctl ? LREG(LDC_CH_RD_OFST) : rd;
    unsigned chfmt = chctl ? extract32(ctrl, 17, 2) : extract32(ctrl, 7, 2);
    uint32_t ibuf = LREG(LDC_IBUF_PIX_START);
    LdcPlane *y = &f->plane[0], *c = &f->plane[1];

    f->ibuf_x = extract32(ibuf, 0, 13);
    f->ibuf_y = extract32(ibuf, 16, 13);
    *y = (LdcPlane) {
        .on = mode != 3 && mode <= 6,
        .base = deposit64(LREG(LDC_RD_BASE_L) & ~0xfu, 32, 16,
                          LREG(LDC_RD_BASE_H)),
        .ofst = extract32(rd, 4, 12) << 4,
        .mod = (ctrl & CTRL_IP_CIRCEN) ? extract32(rd, 16, 14) : 0,
        .bpp_num = f->bpp_num,
        .bpp_den = f->bpp_den,
        .ydiv = 1,
    };
    *c = (LdcPlane) {
        .on = mode >= 2 && mode <= 6,
        .base = deposit64(LREG(LDC_RD_420C_BASE_L) & ~0xfu, 32, 16,
                          LREG(LDC_RD_420C_BASE_H)),
        .ofst = extract32(chrd, 4, 12) << 4,
        .mod = (ctrl & CTRL_IP_CIRCEN) ? extract32(chrd, 16, 14) : 0,
        .bpp_num = chfmt == 0 ? 1 : chfmt == 1 ? 3 : 2,
        .bpp_den = chfmt == 1 ? 2 : 1,
        .ydiv = (mode == 2 || mode == 3) ? 2 : 1,
    };
    if (mode == 6) {
        c->bpp_num *= 2;        /* Y2Y3 interleaved */
    }
    if (mode > 6) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: LDC CTRL "
                      "IP_DATAMODE %u is reserved\n", s->instance, mode);
    }
}

uint32_t ti_vpac_ldc_frame(TIJ784S4VpacState *s)
{
    uint32_t ctrl = LREG(LDC_CTRL);
    uint32_t frsz = LREG(LDC_COMPUTE_FRSZ);
    uint32_t init = LREG(LDC_INITXY);
    uint32_t insz = LREG(LDC_INPUT_FRSZ);
    uint32_t mem = LREG(LDC_PRIVATE_MEMSIZE);
    unsigned mode = extract32(ctrl, 3, 4);
    unsigned dfmt = extract32(ctrl, 7, 2);
    int x = extract32(init, 0, 13), y = extract32(init, 16, 13);
    uint32_t ev = 0;
    LdcFrame f = {
        .in_w = extract32(insz, 0, 14),
        .in_h = extract32(insz, 16, 14),
        .attrs = MEMTXATTRS_UNSPECIFIED,
        .fwl = s->ldc_fwl,
        .vpac = s,
    };

    if (s->ldc_requester_id) {
        f.attrs.unspecified = false;
        f.attrs.requester_id = s->ldc_requester_id;
    }

    LREG(LDC_DEBUG_STATUS) = DBG_PROC_STATUS;
    /* TRM 6.7.4.2.5: a, b, d, e S16Q12; c, f S16Q3; 6.7.4.2.6: g, h S16Q23 */
    f.t.a = ldc_s16(LREG(LDC_AFF_AB), 0, 12);
    f.t.b = ldc_s16(LREG(LDC_AFF_AB), 16, 12);
    f.t.c = ldc_s16(LREG(LDC_AFF_CD), 0, 3);
    f.t.d = ldc_s16(LREG(LDC_AFF_CD), 16, 12);
    f.t.e = ldc_s16(LREG(LDC_AFF_EF), 0, 12);
    f.t.f = ldc_s16(LREG(LDC_AFF_EF), 16, 3);
    f.t.pwarp = ctrl & CTRL_PWARPEN;
    f.t.g = ldc_s16(LREG(LDC_PWARP_GH), 0, 23);
    f.t.h = ldc_s16(LREG(LDC_PWARP_GH), 16, 23);
    /* HW-VERIFY(vpac-ldc): HwPad is 2 input pixels for bicubic (CFG.YINT_TYP 0) and 1 for bilinear luma interpolation; TI: TRM 6.7.4.2.9.1 "padding ... based on the interpolation type", the values are silent; check: on an EVM with an identity transform and PIXPAD 0 find the largest OBW x OBH that does not set ERR_STATUS bit 3 for each YINT_TYP */
    f.hwpad = (LREG(LDC_CFG) & CFG_YINT_TYP) ? 1 : 2;
    /* IP_DFMT: 8-bit, 12-bit packed, 12-bit unpacked */
    f.bpp_num = dfmt == 0 ? 1 : dfmt == 1 ? 3 : 2;
    f.bpp_den = dfmt == 1 ? 2 : 1;
    if (mode == 0) {
        /* YUV422 interleaved: two bytes a pixel, 8-bit only (TRM 6.7.4.3.5) */
        f.bpp_num = 2;
        f.bpp_den = 1;
    }
    /*
     * TI: PRIVATE_MEMSIZE is ping and pong together; the YUV420* modes are
     * bounded by luma (TRM 6.7.4.2.18), the chroma-only mode by chroma.
     */
    f.bank_bytes = (mode == 3 ? extract32(mem, 8, 8) : extract32(mem, 0, 8))
                   * 1024 / 2;
    ldc_planes(s, &f, ctrl, mode);
    if (ctrl & CTRL_LDMAPEN) {
        uint32_t msz = LREG(LDC_MESH_FRSZ);

        f.mesh = true;
        f.m = extract32(LREG(LDC_MESHTABLE_CFG), 0, 3);
        f.mesh_w = extract32(msz, 0, 14);
        f.mesh_h = extract32(msz, 16, 14);
        f.mesh_base = deposit64(LREG(LDC_MESH_BASE_L), 32, 16,
                                LREG(LDC_MESH_BASE_H));
        f.mesh_ofst = extract32(LREG(LDC_MESH_OFST), 4, 12) << 4;
        /* the mesh memory is ping and pong together, as the pixel memory */
        f.mesh_bank = extract32(mem, 16, 8) * 1024 / 2;
        if (!f.mesh_w || !f.mesh_h) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-vpac%u: LDC LDMAPEN "
                          "with MESH_FRSZ %dx%d\n", s->instance, f.mesh_w,
                          f.mesh_h);
            f.mesh_w = MAX(f.mesh_w, 1);
            f.mesh_h = MAX(f.mesh_h, 1);
        }
    }

    if (ctrl & CTRL_REGMODE_EN) {
        uint32_t w12 = LREG(LDC_REGN_W12_SZ), h12 = LREG(LDC_REGN_H12_SZ);
        const int rw[3] = { extract32(w12, 0, 14), extract32(w12, 16, 14),
                            extract32(LREG(LDC_REGN_W3_SZ), 0, 14) };
        const int rh[3] = { extract32(h12, 0, 14), extract32(h12, 16, 14),
                            extract32(LREG(LDC_REGN_H3_SZ), 0, 14) };
        int ry = y;

        /* HW-VERIFY(vpac-ldc): region j is row j / 3, column j % 3 of the 3x3 slices, a slice of size 0 is absent; TI: TRM 6.7.4.2.10 and 6.7.4.2.10.2 give the slices and the subset support, the order of REGION_CTRL_j is silent; check: on an EVM with three slices each way give only REGION_OUT_BLKSZ_1 an overflowing block and read PIXMEMOVF_BLK X against W1 */
        for (int r = 0; r < 3; r++) {
            int rx = x;

            for (int c = 0; c < 3; c++) {
                int j = r * 3 + c;

                if (LREG(LDC_REGION_CTRL(j)) & BIT(0)) {
                    ldc_region(s, &f, rx, ry, rw[c], rh[r],
                               LREG(LDC_REGION_OUT_BLKSZ(j)));
                }
                rx += rw[c];
            }
            ry += rh[r];
        }
    } else {
        ldc_region(s, &f, x, y, extract32(frsz, 0, 14),
                   extract32(frsz, 16, 14), LREG(LDC_OUT_BLKSZ));
    }

    LREG(LDC_FR_PDFTCH) = MIN(f.pbytes, UINT32_MAX);
    LREG(LDC_FR_MDFTCH) = MIN(f.mbytes, UINT32_MAX);
    LREG(LDC_ERR_STATUS) |= f.err;
    if (f.rstatus) {
        LREG(LDC_ERR_STATUS) = deposit32(LREG(LDC_ERR_STATUS), 8, 3,
                                         f.rstatus);
        ev |= BIT(TI_LDC_EV_VBUSM_RD_ERR);
    }
    if (f.err & ERR_P_IBLK_OUTB) {
        ev |= BIT(TI_LDC_EV_PIX_IBLK_OUTOFBOUND);
    }
    if (f.err & ERR_M_IBLK_OUTB) {
        ev |= BIT(TI_LDC_EV_MESH_IBLK_OUTOFBOUND);
    }
    if (f.err & ERR_M_IBLK_MEMOVF) {
        ev |= BIT(TI_LDC_EV_MESH_IBLK_MEMOVF);
    }
    if (f.err & ERR_P_IBLK_MEMOVF) {
        ev |= BIT(TI_LDC_EV_PIX_IBLK_MEMOVF);
    }
    if (f.err & ERR_IFRAME_OUTB) {
        ev |= BIT(TI_LDC_EV_IFR_OUTOFBOUND);
    }
    if (f.err & ERR_INT_SZOVF) {
        ev |= BIT(TI_LDC_EV_INT_SZOVF);
    }
    return ev;
}

const VMStateDescription vmstate_ti_vpac_ldc = {
    .name = "ti-j784s4-vpac/ldc",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(ldc_pong, TIJ784S4VpacState,
                             TI_VPAC_LDC_PONG_WORDS),
        VMSTATE_END_OF_LIST()
    },
};
