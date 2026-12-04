/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI J784S4 DSS_DSI (Cadence DSI TX + TI wrapper) and DPHY_TX register
 * models.
 *
 * DSS_DSIn (TRM SPRUJ52E 12.6.4, workbook sheet 101_DSS_DSI0):
 *   the Cadence DSI TX registers, 0x000-0x244 of a 1 MiB window
 *   (DSI0 0x04800000, DSI1 0x04900000), and the TI wrapper
 *   (DSI_REVISION ... DSI_0_ASF_STATUS, DSI0 0x04710000, DSI1 0x04720000).
 *   The ECC aggregator at 0x04700000 is hw/arm/ti-j784s4-periph-ecc.c.inc.
 * DPHY_TXn (TRM 12.8, workbook sheet 99_DPHY_TX0): the Cadence D-PHY TX
 *   and its TI WIZ registers (0xF00-0xFFC), 4 KiB (0x04480000, 0x04481000).
 *
 * Registers, reset values and access types are generated from TI's
 * register workbook into ti-j784s4-dsi-regs.c.inc by
 * scripts/ti-dsi-gen-regs.py.  The behaviour on top of the sheets is
 * register level only, what TI's Linux 11.02.18 drivers cdns-dsi-core.c,
 * cdns-dsi-j721e.c and cdns-dphy.c (ti,j721e-dphy ops) read back:
 *   - DPHY_TX (TRM 12.8): the CMN start-up state machine (SSM_EN, the
 *     lane reset, CMN power and the PSM divider) and its calibration wait
 *     SSM_WAIT_BGCAL_EN us; the PLL (PD, PSO, the divider set from WIZ
 *     PLL_CTRL or the PMA test overrides, checked against the reference
 *     clock, PFD and VCO ranges of sheet 99) locking 10 us after both;
 *     O_CMN_READY on lock and TX_MODE_EN; a timer tells the DSI;
 *   - DSI: MCTL_MAIN_STS PLL_LCK follows the D-PHY's lock, CLKLANE_READY
 *     and DATn_READY follow the lane reset and start bits; the status
 *     flags, their clear registers and the FUNC interrupt line follow the
 *     edge rule of TRM 12.6.4.7.4.1;
 *   - direct commands (TRM 12.6.4.7.5): a write or trigger request
 *     completes once data lane 1 is ready (WRITE_COMPLETED /
 *     TRIGGER_COMPLETED, sticky, their flags and the interrupt); reads, TE
 *     and BTA requests get no answer, as with no peripheral on the link;
 *   - ASF (sheet 101 ASF_INT_*): ASF_INT_TEST sets ASF_INT_RAW_STATUS,
 *     ASF_INT_STATUS reads RAW & ~ASF_INT_MASK, a write of 1 to either
 *     clears the bit in both; ASF_FATAL_NONFATAL_SELECT steers each
 *     unmasked bit to the fatal or the non-fatal output (ESM0); the
 *     wrapper's DSI_DSI_0_ASF_STATUS shows RAW.
 * Not modelled: no DSI packet leaves the model (no panel: video and
 * command modes, the test pattern generator, DSC, ULPS, read data); no
 * D-PHY error or timeout is raised, and no ASF monitor (SRAM, transaction
 * timeout, protocol, parity) raises a fault: only ASF_INT_TEST does.
 * docs/j784s4/blocks/dss/model.md has the list and the HW-VERIFY marks.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qapi/error.h"
#include "hw/display/ti-j784s4-dsi.h"

typedef struct TIJ784S4DsiReg {
    uint32_t off;
    uint32_t reset;
    uint32_t wmask;     /* R/W */
    uint32_t w1c;       /* R/W1TC */
    uint32_t w1s;       /* R/W1TS */
    uint32_t wo;        /* W: write-only, reads 0 */
    uint32_t line;      /* sheet line */
    const char *name;
} TIJ784S4DsiReg;

#include "ti-j784s4-dsi-regs.c.inc"

static const TIJ784S4DsiReg *dsi_find(const TIJ784S4DsiReg *t, size_t n,
                                      hwaddr off)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].off == off) {
            return &t[i];
        }
    }
    return NULL;
}

static void dsi_reset_regs(uint32_t *regs, const TIJ784S4DsiReg *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        regs[t[i].off / 4] = t[i].reset;
    }
}

/* Plain register file write: R/W, R/W1TC and R/W1TS fields. */
static uint32_t dsi_reg_write(const TIJ784S4DsiReg *r, uint32_t old,
                              uint32_t val)
{
    uint32_t v = (old & ~r->wmask) | (val & r->wmask);

    v &= ~(val & r->w1c);
    v |= val & r->w1s;
    return v;
}

/* ---- DPHY_TX ---------------------------------------------------------- */

#define DPHY_CMN_SSM            0x020   /* CMN0_CMN_DIG_TBIT2 */
#define  DPHY_CMN_SSM_EN        BIT(0)
#define  DPHY_CMN_SSM_WAIT_SHIFT 1      /* SSM_WAIT_BGCAL_EN 8:1, in us */
#define  DPHY_CMN_SSM_WAIT_MASK 0xff
#define  DPHY_CMN_TX_MODE_EN    BIT(9)
#define DPHY_CMN_FBDIV          0x04c   /* CMN0_CMN_DIG_TBIT13 */
#define  DPHY_FB_LOW_TM_SHIFT   22
#define  DPHY_FB_LOW_TM_SEL     BIT(21)
#define  DPHY_FB_HIGH_TM_SHIFT  11
#define  DPHY_FB_HIGH_TM_SEL    BIT(10)
#define  DPHY_FB_TM_MASK        0x3ff
#define DPHY_CMN_OPIPDIV        0x050   /* CMN0_CMN_DIG_TBIT14 */
#define  DPHY_OP_DIV_TM_SHIFT   7
#define  DPHY_OP_DIV_TM_MASK    0x3f
#define  DPHY_OP_DIV_TM_SEL     BIT(6)
#define  DPHY_IP_DIV_TM_SHIFT   1
#define  DPHY_IP_DIV_TM_MASK    0x1f
#define  DPHY_IP_DIV_TM_SEL     BIT(0)
/*
 * HW-VERIFY(dsi): CLK0_TX_DIG_TBIT14 (0x154) and DL0-3_TX_DIG_TBIT20 (0x26C + 100h * k) are 32-bit R/W lane test muxes whose _SEL bits hand analog lane inputs (isolation, DPDN load, HSTX data rate, BIST, ULPS, LPTX/HSTX reset and request, LDO reference, global power-down) to the value bit; the model stores them and they change neither PLL lock, O_CMN_READY nor the DSI lane ready bits (it has no analog lane); TI: sheet 99 names each forced signal, not what the digital lane state machine or the DSI controller sees when one is forced; check: on a board with a DSI panel running under Linux, write 0x04480154 = 0x3 (CLK0 GLOBAL_PD_SEL and GLOBAL_PD) and read 0x04800024 and 0x04480F08: bit 1 and bit 31 still set means forcing a lane leaves ready alone
 */
#define DPHY_CLK0_TX_TBIT14     0x154   /* CLK0_TX_DIG_TBIT14 */
#define DPHY_DL_TX_TBIT20(k)    (0x26c + 0x100 * (k))   /* DLk_TX_DIG_TBIT20 */
#define DPHY_PCS_PSM_CFG        0xb04   /* PCS_TX_DIG_TBIT1 */
#define  DPHY_PCS_PSM_FREQ_EN   BIT(0)
#define  DPHY_PCS_PSM_FREQ_SHIFT 1
#define DPHY_WIZ_PLL_CTRL       0xf04
#define  DPHY_PLL_LOCK          BIT(31)
#define  DPHY_PLL_PSO           BIT(29)
#define  DPHY_PLL_PD            BIT(28)
#define  DPHY_PLL_FBDIV_SHIFT   16
#define  DPHY_PLL_FBDIV_MASK    0x3ff
#define  DPHY_PLL_OPDIV_SHIFT   8
#define  DPHY_PLL_OPDIV_MASK    0x3f
#define  DPHY_PLL_IPDIV_MASK    0x1f
#define DPHY_WIZ_STATUS         0xf08
#define  DPHY_O_CMN_READY       BIT(31)
#define  DPHY_O_SUPPLY_CORE_PG  BIT(2)
#define  DPHY_O_SUPPLY_IO_PG    BIT(1)
#define DPHY_WIZ_RST_CTRL       0xf0c
#define  DPHY_LANE_RSTB_CMN     BIT(31)
#define DPHY_WIZ_PSM_FREQ       0xf10
#define  DPHY_PSM_FREQ_MASK     0xff
#define DPHY_WIZ_IPCONFIG       0xf14
#define  DPHY_PSO_CMN           BIT(31)

/*
 * HW-VERIFY(dsi): the PLL locks 10 us after it is powered with a valid divider set and the start-up calibration wait is over; TI: sheet 99 PLL_CTRL says only "PLL has got locked", no lock time (the PMA specification is not public); TI Linux cdns-dphy.c:21, :268-284 and :419-430 polls lock and then ready for 1 ms each; check: on a board, after the power-up below, sample 0x04480F04 bit 31 in a tight loop timed by the GTC counter: the time from the CMN0_CMN_DIG_TBIT2 write to bit 31 minus SSM_WAIT_BGCAL_EN us is the lock time
 */
#define DPHY_PLL_LOCK_NS        10000

/*
 * HW-VERIFY(dsi): the PLL VCO (DPHY_REF_CLK / IPDIV * FBDIV) must lie between 2500 MHz and 5120 MHz plus one PFD step, the PFD (DPHY_REF_CLK / IPDIV) between 9.6 MHz and less than 19.2 MHz, IPDIV one of 1/2/4/8 and OPDIV one of 1/2/4/8/16, or the PLL never locks; TI: sheet 99 PLL_CTRL gives these IPDIV and OPDIV values with their reference clock and data rate ranges (VCO = 2 * OPDIV * data rate: 2500-5000 MHz from the OPDIV table) but does not say what happens outside them; the upper bound is widened to what TI Linux cdns-dphy.c:117-159 programs (ceil of FBDIV, opdiv 16 up to 160 Mbps); check: on a board write 0x04480F04 = 0x01000102 (IPDIV 2, OPDIV 1, FBDIV 256: VCO 2458 MHz) through the power-up below: bit 31 never set means the range holds
 */
#define DPHY_VCO_MIN_HZ         2500000000ULL
#define DPHY_VCO_MAX_HZ         5120000000ULL
#define DPHY_PFD_MIN_HZ         9600000ULL
#define DPHY_PFD_MAX_HZ         19200000ULL

static uint32_t dphy_field(TIJ784S4DphyTxState *s, hwaddr off, int shift,
                           uint32_t mask)
{
    return (s->regs[off / 4] >> shift) & mask;
}

/*
 * The PLL divider set the PMA runs with.
 * HW-VERIFY(dsi): CMN0_CMN_DIG_TBIT14 IP_DIV_TM / OP_DIV_TM (0x050) replace WIZ PLL_CTRL IPDIV / OPDIV when their _SEL bit is set, and CMN0_CMN_DIG_TBIT13 FB_DIV_LOW_TM / FB_DIV_HIGH_TM (0x04C) replace the low / high counts the PMA derives from WIZ FBDIV (low = FBDIV / 4 - 2, high = FBDIV - low - 2, so FBDIV = low + high + 2); TI: sheet 99 says "forced from test registers" and "forced value for" these, not how the WIZ values reach the PMA; TI Linux cdns-dphy.c:212-229 (the Cadence reference ops) programs the same divider set through TBIT13/TBIT14 with these formulas; check: on a board, power up with WIZ FBDIV 0 (no lock) but 0x0448004C = (108 << 22) | (330 << 11) | 0x200400 and 0x04480050 = (2 << 7) | 0x40 | (2 << 1) | 1: bit 31 of 0x04480F04 set means the overrides apply
 */
static void dphy_pll_cfg(TIJ784S4DphyTxState *s, uint32_t *ip, uint32_t *op,
                         uint32_t *fb)
{
    uint32_t opip = s->regs[DPHY_CMN_OPIPDIV / 4];
    uint32_t fbr = s->regs[DPHY_CMN_FBDIV / 4];
    uint32_t wfb = dphy_field(s, DPHY_WIZ_PLL_CTRL, DPHY_PLL_FBDIV_SHIFT,
                              DPHY_PLL_FBDIV_MASK);

    *ip = (opip & DPHY_IP_DIV_TM_SEL) ?
          dphy_field(s, DPHY_CMN_OPIPDIV, DPHY_IP_DIV_TM_SHIFT,
                     DPHY_IP_DIV_TM_MASK) :
          dphy_field(s, DPHY_WIZ_PLL_CTRL, 0, DPHY_PLL_IPDIV_MASK);
    *op = (opip & DPHY_OP_DIV_TM_SEL) ?
          dphy_field(s, DPHY_CMN_OPIPDIV, DPHY_OP_DIV_TM_SHIFT,
                     DPHY_OP_DIV_TM_MASK) :
          dphy_field(s, DPHY_WIZ_PLL_CTRL, DPHY_PLL_OPDIV_SHIFT,
                     DPHY_PLL_OPDIV_MASK);
    if (fbr & (DPHY_FB_LOW_TM_SEL | DPHY_FB_HIGH_TM_SEL)) {
        int64_t low = (int64_t)wfb / 4 - 2;
        int64_t high = (int64_t)wfb - low - 2;
        int64_t sum;

        if (fbr & DPHY_FB_LOW_TM_SEL) {
            low = dphy_field(s, DPHY_CMN_FBDIV, DPHY_FB_LOW_TM_SHIFT,
                             DPHY_FB_TM_MASK);
        }
        if (fbr & DPHY_FB_HIGH_TM_SEL) {
            high = dphy_field(s, DPHY_CMN_FBDIV, DPHY_FB_HIGH_TM_SHIFT,
                              DPHY_FB_TM_MASK);
        }
        sum = low + high + 2;
        *fb = sum > 0 ? sum : 0;
    } else {
        *fb = wfb;
    }
}

static bool dphy_pll_cfg_valid(TIJ784S4DphyTxState *s)
{
    uint32_t ip, op, fb;
    uint64_t pfd, vco;

    dphy_pll_cfg(s, &ip, &op, &fb);
    if ((ip != 1 && ip != 2 && ip != 4 && ip != 8) ||
        (op != 1 && op != 2 && op != 4 && op != 8 && op != 16) || !fb) {
        return false;
    }
    pfd = s->pll_ref_hz / ip;
    vco = pfd * fb;
    return pfd >= DPHY_PFD_MIN_HZ && pfd < DPHY_PFD_MAX_HZ &&
           vco >= DPHY_VCO_MIN_HZ && vco - pfd <= DPHY_VCO_MAX_HZ;
}

/* The divided PSM clock: PCS_TX_DIG_TBIT1 when its _EN is set, else WIZ. */
static uint32_t dphy_psm_div(TIJ784S4DphyTxState *s)
{
    if (s->regs[DPHY_PCS_PSM_CFG / 4] & DPHY_PCS_PSM_FREQ_EN) {
        return dphy_field(s, DPHY_PCS_PSM_CFG, DPHY_PCS_PSM_FREQ_SHIFT,
                          DPHY_PSM_FREQ_MASK);
    }
    return dphy_field(s, DPHY_WIZ_PSM_FREQ, 0, DPHY_PSM_FREQ_MASK);
}

/*
 * HW-VERIFY(dsi): the CMN start-up state machine runs while CMN0_CMN_DIG_TBIT2 O_CMN_SSM_EN (0x020 bit 0) is 1, WIZ RST_CTRL LANE_RSTB_CMN (0xF0C bit 31) is 1, IPCONFIG PSO_CMN (0xF14 bit 31) is 0 and the PSM divider (WIZ PSM_FREQ, or PCS_TX_DIG_TBIT1 when its bit 0 is set) is not 0; its calibrations end SSM_WAIT_BGCAL_EN us (bits 8:1, 14h at reset) after it starts, the divided PSM clock taken as the 1 MHz TI asks for; any of them dropping stops it and loses lock and ready; RST_CTRL does not reset the PMA registers; TI: sheet 99 names SSM_EN "Enable CMN startup state machine", SSM_WAIT_BGCAL_EN "Wait time for Calibrations enable after bandgap is enabled (in us)", PSM_FREQ "such that the internal psm frequency ... is 1 MHz" and LANE_RSTB_CMN "required to be released after APB register programming", not the order inside the PMA; TI Linux cdns-dphy.c:367-417 programs PSM, PLL and reset before SSM_EN; check: on a board power up as TI Linux does with 0x04480020 = 0x201 | (200 << 1) (a 200 us wait): bit 31 of 0x04480F04 rises about 200 us after that write; then write 0x04480F10 = 0 and read 0x04480F08: bit 31 clear means a stopped PSM clock stops the PHY
 */
static bool dphy_ssm_run(TIJ784S4DphyTxState *s)
{
    return (s->regs[DPHY_CMN_SSM / 4] & DPHY_CMN_SSM_EN) &&
           (s->regs[DPHY_WIZ_RST_CTRL / 4] & DPHY_LANE_RSTB_CMN) &&
           !(s->regs[DPHY_WIZ_IPCONFIG / 4] & DPHY_PSO_CMN) &&
           dphy_psm_div(s) != 0;
}

/* The PLL powered (PLL_PD and PLL_PSO 0) with a valid divider set. */
static bool dphy_pll_run(TIJ784S4DphyTxState *s)
{
    return dphy_ssm_run(s) &&
           !(s->regs[DPHY_WIZ_PLL_CTRL / 4] & (DPHY_PLL_PD | DPHY_PLL_PSO)) &&
           dphy_pll_cfg_valid(s);
}

static uint32_t dphy_pll_cfg_word(TIJ784S4DphyTxState *s)
{
    uint32_t ip, op, fb;

    dphy_pll_cfg(s, &ip, &op, &fb);
    return ip | (op << 8) | (fb << 16);
}

/* Virtual time the PLL locks at, or INT64_MAX when it is not starting. */
static int64_t dphy_lock_at(TIJ784S4DphyTxState *s)
{
    int64_t cal;

    if (s->ssm_start_ns < 0 || s->pll_start_ns < 0) {
        return INT64_MAX;
    }
    cal = s->ssm_start_ns +
          (int64_t)dphy_field(s, DPHY_CMN_SSM, DPHY_CMN_SSM_WAIT_SHIFT,
                              DPHY_CMN_SSM_WAIT_MASK) * 1000;
    return MAX(cal, s->pll_start_ns) + DPHY_PLL_LOCK_NS;
}

bool ti_j784s4_dphy_tx_pll_locked(TIJ784S4DphyTxState *s)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= dphy_lock_at(s);
}

/*
 * TRM 12.8.2 (Tables 12-483, 12-484) and sheet 76 DPHY_TX0_CTRL /
 * DPHY_TX1_CTRL LANE_FUNC_SEL (bits 1:0): 0 puts DSI_n's PPI on DPHY_TXn,
 * 1 CSI_TX_IFn's, the other values are reserved; reset 0.
 * HW-VERIFY(dsi): with LANE_FUNC_SEL not 0 the DSI sees neither the PHY's PLL lock nor lane ready (MCTL_MAIN_STS bits 0-5 and MCTL_LANE_STS read 0, a falling edge of each sets its flag), as the whole PPI including dphy_pll_lock goes to CSI_TX_IF; a reserved value connects neither; TI: TRM 12.8.2 shows the PHY's PPI signals going to DSI or CSI-TX by the mode and sheet 76 calls 2-3 reserved, without saying whether the lock output is muxed too; check: on a board with Linux driving a DSI panel on DSI0, write 0x00104300 = 1 (CTRL_MMR0 partition 1 unlocked) and read 0x04800024: 0 means the model is right, 0x3f after writing 0 back
 */
bool ti_j784s4_dphy_tx_ppi_is_dsi(TIJ784S4DphyTxState *s)
{
    return !s->ppi_sel || (s->ppi_sel(s->ppi_sel_opaque) & 3) == 0;
}

void ti_j784s4_dphy_tx_ppi_changed(TIJ784S4DphyTxState *s)
{
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

/*
 * HW-VERIFY(dsi): WIZ STATUS O_CMN_READY (0x04480F08 bit 31) reads 1 when the PLL is locked and CMN0_CMN_DIG_TBIT2 O_CMN_TX_MODE_EN (bit 9) is set, and O_SUPPLY_CORE_PG / O_SUPPLY_IO_PG (bits 2, 1) always read 1; TI: sheet 99 says only "System Should check this during Power up Initialisation" and "the core/IO supply is good", not when ready rises or what the supply bits read on a powered board; TI Linux cdns-dphy.c:277-283 polls bit 31 after the lock; check: on a board after Linux has powered the D-PHY for a DSI panel (or after the PLL_CTRL check above), read 0x04480F08: 0x80000006 means the model is right; then clear bit 9 of 0x04480020 and read again: bit 31 clear means ready needs TX_MODE_EN
 */
static bool dphy_cmn_ready(TIJ784S4DphyTxState *s)
{
    return ti_j784s4_dphy_tx_pll_locked(s) &&
           (s->regs[DPHY_CMN_SSM / 4] & DPHY_CMN_TX_MODE_EN);
}

/*
 * Follow the start-up machine and the PLL after a register change: note
 * when each starts, restart the lock on a new divider set, arm the timer
 * for the lock and tell the DSI.
 * HW-VERIFY(dsi): a new divider set while the PLL runs drops the lock and relocks DPHY_PLL_LOCK_NS later; TI: sheet 99 silent; TI Linux programs the dividers only before SSM_EN; check: on a locked board change 0x04480F04 FBDIV by one and read bit 31 at once: 0 means the PLL relocks
 */
static void dphy_tx_update(TIJ784S4DphyTxState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    int64_t at;

    if (!dphy_ssm_run(s)) {
        s->ssm_start_ns = -1;
    } else if (s->ssm_start_ns < 0) {
        s->ssm_start_ns = now;
    }
    if (!dphy_pll_run(s)) {
        s->pll_start_ns = -1;
    } else {
        uint32_t cfg = dphy_pll_cfg_word(s);

        if (s->pll_start_ns < 0 || cfg != s->pll_cfg) {
            s->pll_start_ns = now;
        }
        s->pll_cfg = cfg;
    }
    at = dphy_lock_at(s);
    if (at != INT64_MAX && at > now) {
        timer_mod(s->timer, at);
    } else {
        timer_del(s->timer);
    }
    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

static void dphy_tx_timer(void *opaque)
{
    TIJ784S4DphyTxState *s = opaque;

    if (s->notify) {
        s->notify(s->notify_opaque);
    }
}

static uint64_t dphy_tx_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DphyTxState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dphy_tx_regs,
                                       ARRAY_SIZE(ti_dphy_tx_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dphy-tx: read of 0x%03" HWADDR_PRIx
                      ": no register\n", off);
        return 0;
    }
    switch (off) {
    case DPHY_WIZ_PLL_CTRL:
        return (s->regs[off / 4] & ~DPHY_PLL_LOCK) |
               (ti_j784s4_dphy_tx_pll_locked(s) ? DPHY_PLL_LOCK : 0);
    case DPHY_WIZ_STATUS:
        return (dphy_cmn_ready(s) ? DPHY_O_CMN_READY : 0) |
               DPHY_O_SUPPLY_CORE_PG | DPHY_O_SUPPLY_IO_PG;
    }
    return s->regs[off / 4] & ~r->wo;
}

static void dphy_tx_write(void *opaque, hwaddr off, uint64_t val,
                          unsigned size)
{
    TIJ784S4DphyTxState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dphy_tx_regs,
                                       ARRAY_SIZE(ti_dphy_tx_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dphy-tx: write of 0x%03" HWADDR_PRIx
                      ": no register\n", off);
        return;
    }
    s->regs[off / 4] = dsi_reg_write(r, s->regs[off / 4], val);
    dphy_tx_update(s);
}

static const MemoryRegionOps dphy_tx_ops = {
    .read = dphy_tx_read,
    .write = dphy_tx_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void dphy_tx_reset(DeviceState *dev)
{
    TIJ784S4DphyTxState *s = TI_J784S4_DPHY_TX(dev);

    memset(s->regs, 0, sizeof(s->regs));
    dsi_reset_regs(s->regs, ti_dphy_tx_regs, ARRAY_SIZE(ti_dphy_tx_regs));
    s->ssm_start_ns = -1;
    s->pll_start_ns = -1;
    s->pll_cfg = 0;
    dphy_tx_update(s);
}

static void dphy_tx_init(Object *obj)
{
    TIJ784S4DphyTxState *s = TI_J784S4_DPHY_TX(obj);

    memory_region_init_io(&s->iomem, obj, &dphy_tx_ops, s,
                          "ti-j784s4-dphy-tx", TI_DPHY_TX_WINDOW);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static void dphy_tx_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4DphyTxState *s = TI_J784S4_DPHY_TX(dev);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dphy_tx_timer, s);
}

static const VMStateDescription vmstate_dphy_tx = {
    .name = TYPE_TI_J784S4_DPHY_TX,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIJ784S4DphyTxState, TI_DPHY_TX_REG_WORDS),
        VMSTATE_INT64(ssm_start_ns, TIJ784S4DphyTxState),
        VMSTATE_INT64(pll_start_ns, TIJ784S4DphyTxState),
        VMSTATE_UINT32(pll_cfg, TIJ784S4DphyTxState),
        VMSTATE_TIMER_PTR(timer, TIJ784S4DphyTxState),
        VMSTATE_END_OF_LIST()
    }
};

/*
 * HW-VERIFY(dsi): DPHY_REF_CLK runs at 19.2 MHz (HFOSC0), as TI's dtb assigns (k3-j784s4-j742s2-main-common.dtsi dphy_tx0 assigned-clock-rates); TI: TISCI clock data names device 402 clock 3 DPHY_REF_CLK with HFOSC0 as one parent, not the board's choice; check: read the rate with TISCI get_freq(402, 3) on a board: 19200000 means the default is right
 */
static const Property dphy_tx_props[] = {
    DEFINE_PROP_UINT32("pll-ref-hz", TIJ784S4DphyTxState, pll_ref_hz,
                       19200000),
};

static void dphy_tx_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = dphy_tx_realize;
    device_class_set_legacy_reset(dc, dphy_tx_reset);
    device_class_set_props(dc, dphy_tx_props);
    dc->vmsd = &vmstate_dphy_tx;
    dc->desc = "TI J784S4 DPHY_TX (Cadence D-PHY TX + WIZ)";
}

/* ---- DSI -------------------------------------------------------------- */

#define DSI_MCTL_MAIN_EN        0x00c
#define  DSI_CLK_LANE_EN        BIT(3)
#define  DSI_DATA_LANE_START(l) BIT(4 + (l))
#define DSI_MCTL_DPHY_CFG0      0x010
#define  DSI_DPHY_C_RSTB        BIT(20)
#define  DSI_DPHY_D_RSTB(l)     BIT(16 + (l))
#define DSI_MCTL_MAIN_STS       0x024
#define  DSI_PLL_LCK            BIT(0)
#define  DSI_CLKLANE_READY      BIT(1)
#define  DSI_DAT_READY(l)       BIT(2 + (l))
#define DSI_MCTL_LANE_STS       0x02c
#define  DSI_LANE_DPHY_PLL_LOCK BIT(17)
#define  DSI_LANE_C_TX_READY_HS BIT(18)
#define DSI_MCTL_MAIN_STS_CTL   0x130
#define DSI_MCTL_DPHY_ERR_CTL1  0x148
#define DSI_STS_CLR_FIRST       0x150   /* MCTL_MAIN_STS_CLR */
#define DSI_STS_CLR_LAST        0x168   /* MCTL_DPHY_ERR_CLR */
#define DSI_CLR_TO_FLAG         0x20    /* xxx_CLR + 20h = xxx_FLAG */
#define DSI_MCTL_MAIN_STS_FLAG  0x170
#define DSI_MCTL_DPHY_ERR_FLAG  0x188
#define DSI_DPI_IRQ_EN          0x1a0
#define DSI_DPI_IRQ_CLR         0x1a4
#define DSI_DPI_IRQ_STS         0x1a8
#define DSI_ASF_INT_STATUS      0x200
#define DSI_ASF_INT_RAW_STATUS  0x204
#define DSI_ASF_INT_MASK        0x208
#define DSI_ASF_INT_TEST        0x20c
#define DSI_ASF_FATAL_SELECT    0x210   /* ASF_FATAL_NONFATAL_SELECT */
#define  DSI_ASF_INT_ALL        0x7f
#define DSI_WRAP_ASF_STATUS     0x010   /* DSI_DSI_0_ASF_STATUS */
#define DSI_DIRECT_CMD_SETTINGS 0x084   /* DIRECT_CMD_MAIN_SETTINGS */
#define  DSI_CMD_NAT_MASK       7
#define  DSI_CMD_NAT_WRITE      0
#define  DSI_CMD_NAT_TRIGGER    5
#define DSI_DIRECT_CMD_SEND     0x080
#define DSI_DIRECT_CMD_STS      0x088
#define  DSI_CMD_TRANSMISSION   BIT(0)
#define  DSI_WRITE_COMPLETED    BIT(1)
#define  DSI_TRIGGER_COMPLETED  BIT(2)
#define DSI_DIRECT_CMD_STS_CTL  0x138
#define DSI_DIRECT_CMD_STS_CLR  0x158
#define DSI_DIRECT_CMD_STS_FLAG 0x178
/* The status banks: <bank>_STS_CTL at 0x130 + 4 * n, its _FLAG at 0x170 + 4 * n */
#define DSI_STS_BANKS           6
/* The MCTL_MAIN_STS bits the model can raise (PLL, clock, 4 data lanes). */
#define DSI_MAIN_STS_MODELLED   0x3f

/*
 * HW-VERIFY(dsi): MCTL_MAIN_STS PLL_LCK (0x04800024 bit 0) and MCTL_LANE_STS DPHY_PLL_LOCK (bit 17) copy DPHY_TX0's WIZ PLL_CTRL PLL_LOCK, whatever MCTL_DPHY_CFG0's PLL_PSO/PLL_PDN outputs are; TI: sheet 101 says PLL_LCK is "data coming from DCB [if DSI link is PLL master] or copy of pll_en [if DSI link is target]" and DPHY_PLL_LOCK "value of dphy_pll_lock input", not which applies on J784S4 (TI Linux cdns-dsi-core.c:654-658 polls it 100 us after dropping PLL_PSO/PLL_PDN, with only a WARN); check: with Linux driving a DSI panel, read 0x04800024 and 0x0480002C (bit 0 and bit 17 set); then set bit 28 (PLL_PD) of 0x04480F04: both clear means the model is right
 * HW-VERIFY(dsi): CLKLANE_READY (bit 1) reads 1 when PLL_LCK, MCTL_DPHY_CFG0 DPHY_C_RSTB (0x04800010 bit 20) and MCTL_MAIN_EN CLK_LANE_EN (0x0480000C bit 3) are set, DATn_READY (bit 2+n) when PLL_LCK, DPHY_D_RSTB bit 16+n and DATA_LANE_START bit 4+n are set, at once and whatever DPHY_C_PDN/D_PDN/CMN_PSO are (TI Linux keeps them all 1 while the lanes run); the lane states in MCTL_LANE_STS read idle (01b / 001b) for a ready lane, start (0) otherwise, and PPI_C_TX_READY_HS (bit 18) follows CLKLANE_READY (TI PDK dss_dctrlDsi.c:1229-1249 polls it after the lanes); TI: sheet 101 and TRM 12.6.4.7.3 ("Start the lane in the DCB ... Wait for lanes ready") do not say which inputs ready needs; TI Linux cdns-dsi-core.c:676-697 and 750-764 sets them in that order and polls 500 ms; check: with a DSI panel running under Linux, read 0x04800024 (bits 1-5 set for 4 lanes) and 0x0480002C, then clear bit 3 of 0x0480000C and read 0x04800024 again: bit 1 clear means ready follows CLK_LANE_EN
 */
static uint32_t dsi_main_sts(TIJ784S4DsiState *s)
{
    uint32_t cfg0 = s->regs[DSI_MCTL_DPHY_CFG0 / 4];
    uint32_t en = s->regs[DSI_MCTL_MAIN_EN / 4];
    uint32_t sts = 0;

    if (!s->dphy || (ti_j784s4_dphy_tx_ppi_is_dsi(s->dphy) &&
                     ti_j784s4_dphy_tx_pll_locked(s->dphy))) {
        sts |= DSI_PLL_LCK;
        if ((cfg0 & DSI_DPHY_C_RSTB) && (en & DSI_CLK_LANE_EN)) {
            sts |= DSI_CLKLANE_READY;
        }
        for (int l = 0; l < 4; l++) {
            if ((cfg0 & DSI_DPHY_D_RSTB(l)) && (en & DSI_DATA_LANE_START(l))) {
                sts |= DSI_DAT_READY(l);
            }
        }
    }
    return sts;
}

static uint32_t dsi_lane_sts(TIJ784S4DsiState *s)
{
    uint32_t sts = dsi_main_sts(s);
    uint32_t v = 0;

    if (sts & DSI_PLL_LCK) {
        v |= DSI_LANE_DPHY_PLL_LOCK;
    }
    if (sts & DSI_CLKLANE_READY) {
        /* CLKLANE_STATE idle; PDK dss_dctrlDsi.c:1229-1249 polls bit 18 */
        v |= DSI_LANE_C_TX_READY_HS | 1;
    }
    if (sts & DSI_DAT_READY(0)) {
        v |= 1 << 2;            /* DATLANE1_STATE (4:2) idle */
    }
    for (int l = 1; l < 4; l++) {
        if (sts & DSI_DAT_READY(l)) {
            v |= 1 << (3 + 2 * l);  /* DATLANE2-4_STATE idle */
        }
    }
    return v;
}

/*
 * TRM 12.6.4.7.4: the line is the OR of every enabled flag, the banks
 * MCTL_MAIN, CMD_MODE, DIRECT_CMD, DIRECT_CMD_RD, VID_MODE and TVG (enables
 * in the low half of <bank>_STS_CTL), MCTL_DPHY_ERR and the DPI bank.
 */
static void dsi_update_irq(TIJ784S4DsiState *s)
{
    uint32_t *r = s->regs;
    bool level =
        (r[DSI_MCTL_DPHY_ERR_FLAG / 4] & r[DSI_MCTL_DPHY_ERR_CTL1 / 4]) ||
        (r[DSI_DPI_IRQ_STS / 4] & r[DSI_DPI_IRQ_EN / 4] & 1);

    for (int n = 0; n < DSI_STS_BANKS; n++) {
        level |= !!(r[(DSI_MCTL_MAIN_STS_FLAG + 4 * n) / 4] &
                    r[(DSI_MCTL_MAIN_STS_CTL + 4 * n) / 4] & 0xffff);
    }
    qemu_set_irq(s->irq, level);
}

/* ASF_INT_STATUS: the raw bits whose ASF_INT_MASK bit is clear */
static uint32_t dsi_asf_status(TIJ784S4DsiState *s)
{
    return s->regs[DSI_ASF_INT_RAW_STATUS / 4] &
           ~s->regs[DSI_ASF_INT_MASK / 4] & DSI_ASF_INT_ALL;
}

/*
 * Sheet 101 ASF_INT_STATUS: any set bit here drives asf_int_fatal or
 * asf_int_nonfatal high;
 * ASF_FATAL_NONFATAL_SELECT: a bit set to one gives the fatal one.
 * HW-VERIFY(dsi): the ASF outputs are levels, high while an unmasked raw bit of their kind is set (the ESM0 inputs are ESM_LVL_EVENT_IN); a mask or select change moves a pending bit at once; TI: sheet 101 as above, silent on pulse or level and on a later mask change; check: on a board, mw.l 0x0480020C 2 (raw only, all masked), then mw.l 0x04800208 0 and read ESM0 RAW 0x00700400 + 0x20 * 7 bit 21 (event 245): set means the mask change raises it
 */
static void dsi_update_asf(TIJ784S4DsiState *s)
{
    uint32_t st = dsi_asf_status(s);
    uint32_t sel = s->regs[DSI_ASF_FATAL_SELECT / 4];

    qemu_set_irq(s->irq_fatal, (st & sel) != 0);
    qemu_set_irq(s->irq_nonfatal, (st & ~sel) != 0);
}

/*
 * HW-VERIFY(dsi): a direct write (DIRECT_CMD_MAIN_SETTINGS CMD_NAT 000b) or trigger request (101b) sent by a DIRECT_CMD_SEND write completes as soon as MCTL_MAIN_STS DAT1_READY (bit 2) is set: DIRECT_CMD_STS CMD_TRANSMISSION (0x04800088 bit 0) reads 1 only until then and WRITE_COMPLETED (bit 1) or TRIGGER_COMPLETED (bit 2) then sets with no transmission time, whatever CMD_SIZE, CMD_LP_EN and the WRDAT FIFO hold; a read, TE or BTA request (001b, 100b, 110b) gets no answer, as with no peripheral on the link: no DIRECT_CMD_STS bit is set; TI: TRM 12.6.4.7.5 and Figure 12-457 give the sequence and the completion bits but not the time nor what the DSI reports when nobody answers a BTA; TI Linux cdns_dsi_transfer() (cdns-dsi-core.c:1179-1210) waits up to 1 s for the completion interrupt; check: with a DSI panel or bridge on DSI0 and Linux cdns-dsi running the link, send a DCS short write (e.g. mipi_dsi_dcs_nop) and read 0x04800088 before the driver clears it (or by hand: 0x04800084 = 0x00010500, 0x04800090 = 0, 0x04800080 = 0): 0x00000002 means the model is right; then with the panel unplugged write 0x04800084 = 0x00010601 (DCS read), 0x04800080 = 0 and read 0x04800088, 0x048000A8 and 0x04800188 after 10 ms: what is set there is the no-answer case
 */
static void dsi_direct_cmd_run(TIJ784S4DsiState *s, uint32_t main_sts)
{
    uint32_t *sts = &s->regs[DSI_DIRECT_CMD_STS / 4];
    uint32_t done;

    if (!(*sts & DSI_CMD_TRANSMISSION) || !(main_sts & DSI_DAT_READY(0))) {
        return;
    }
    done = s->direct_cmd_nat == DSI_CMD_NAT_TRIGGER ? DSI_TRIGGER_COMPLETED
                                                    : DSI_WRITE_COMPLETED;
    *sts = (*sts & ~DSI_CMD_TRANSMISSION) | done;
    /* TRM 12.6.4.7.4.2: direct-command flags on the rising edge only */
    s->regs[DSI_DIRECT_CMD_STS_FLAG / 4] |= done;
}

static void dsi_direct_cmd_send(TIJ784S4DsiState *s)
{
    uint32_t nat = s->regs[DSI_DIRECT_CMD_SETTINGS / 4] & DSI_CMD_NAT_MASK;

    if (nat != DSI_CMD_NAT_WRITE && nat != DSI_CMD_NAT_TRIGGER) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-dsi: direct command type %u: "
                      "no DSI peripheral answers\n", nat);
        return;
    }
    s->direct_cmd_nat = nat;
    s->regs[DSI_DIRECT_CMD_STS / 4] |= DSI_CMD_TRANSMISSION;
}

/*
 * TRM 12.6.4.7.4.1: a rising edge (EDGE bit 16+n = 0) or a falling edge
 * (EDGE = 1) of status bit n sets flag n; the flags ANDed with the enables
 * make the interrupt.
 * HW-VERIFY(dsi): a flag is set on its edge whether or not its enable bit (MCTL_MAIN_STS_CTL bit n) is set, the enable only gates the interrupt; TI: 12.6.4.7.4.1's prose ties the flag's edge toggle to the enable bit being set, but its pseudo-HDL sets reg_flag_sts_d without the enable and ANDs enable_sts_ctl only into irq_n; check: with 0x04800130 = 0, run a DSI start-up (PLL lock), then read 0x04800170: bit 0 set means the model is right
 */
static void dsi_update(TIJ784S4DsiState *s)
{
    uint32_t d = dsi_main_sts(s);
    uint32_t q = s->main_sts_q;
    uint32_t edge = s->regs[DSI_MCTL_MAIN_STS_CTL / 4] >> 16;
    uint32_t rise = ~q & d & ~edge;
    uint32_t fall = q & ~d & edge;

    s->regs[DSI_MCTL_MAIN_STS_FLAG / 4] |= (rise | fall) &
                                           DSI_MAIN_STS_MODELLED;
    s->main_sts_q = d;
    dsi_direct_cmd_run(s, d);
    dsi_update_irq(s);
}

static void dsi_dphy_notify(void *opaque)
{
    dsi_update(opaque);
}

static uint64_t dsi_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DsiState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dsi_regs, ARRAY_SIZE(ti_dsi_regs),
                                       off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dsi: read of 0x%05" HWADDR_PRIx
                      ": no register\n", off);
        return 0;
    }
    switch (off) {
    case DSI_MCTL_MAIN_STS:
        return dsi_main_sts(s);
    case DSI_MCTL_LANE_STS:
        return dsi_lane_sts(s);
    case DSI_ASF_INT_STATUS:
        return dsi_asf_status(s);
    }
    return s->regs[off / 4] & ~r->wo;
}

static void dsi_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4DsiState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dsi_regs, ARRAY_SIZE(ti_dsi_regs),
                                       off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dsi: write of 0x%05" HWADDR_PRIx
                      ": no register\n", off);
        return;
    }
    if (off >= DSI_STS_CLR_FIRST && off <= DSI_STS_CLR_LAST) {
        /* xxx_STS_CLR: write 1 to clear the flag in xxx_STS_FLAG. */
        s->regs[(off + DSI_CLR_TO_FLAG) / 4] &= ~(val & r->wo);
        if (off == DSI_DIRECT_CMD_STS_CLR) {
            /*
             * HW-VERIFY(dsi): DIRECT_CMD_STS_CLR also clears the sticky DIRECT_CMD_STS bit (all but CMD_TRANSMISSION, bit 0, which is live); TI: TRM 12.6.4.7.4.2 lists DIRECT_CMD_STS twice, as "all bits" and as "all bits except bit 0 CMD_TRANSMISSION", sticky until cleared; check: after a DCS write on a running link (0x04800088 reads 2), write 0x04800158 = 0x2 and read 0x04800088 and 0x04800178: bit 1 clear in both means the model is right
             */
            s->regs[DSI_DIRECT_CMD_STS / 4] &=
                ~(val & r->wo & ~DSI_CMD_TRANSMISSION);
        }
    } else if (off == DSI_DPI_IRQ_CLR) {
        s->regs[DSI_DPI_IRQ_STS / 4] &= ~(val & r->wo);
    } else if (off == DSI_ASF_INT_STATUS || off == DSI_ASF_INT_RAW_STATUS) {
        /* a W1C to the raw or the masked status clears the bit in both */
        s->regs[DSI_ASF_INT_RAW_STATUS / 4] &= ~(val & DSI_ASF_INT_ALL);
    } else if (off == DSI_ASF_INT_TEST) {
        /*
         * HW-VERIFY(dsi): a test bit sets the raw bit whatever ASF_INT_MASK holds (the mask only keeps it out of ASF_INT_STATUS and the outputs); TI: sheet 101 ASF_INT_TEST raises one event in the raw and masked status, subject to the mask; ASF_INT_STATUS sets a bit only while its mask bit is 0; check: with 0x04800208 = 0x7F write 0x0480020C = 0x2 and read 0x04800204 (2) and 0x04800200 (0)
         */
        s->regs[DSI_ASF_INT_RAW_STATUS / 4] |= val & DSI_ASF_INT_ALL;
    } else {
        s->regs[off / 4] = dsi_reg_write(r, s->regs[off / 4], val);
        if (off == DSI_DIRECT_CMD_SEND) {
            dsi_direct_cmd_send(s);
        } else if (r->wo) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-dsi: %s: nothing is sent\n",
                          r->name);
        }
    }
    dsi_update(s);
    dsi_update_asf(s);
}

static const MemoryRegionOps dsi_ops = {
    .read = dsi_read,
    .write = dsi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t dsi_wrap_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DsiState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dsi_wrap_regs,
                                       ARRAY_SIZE(ti_dsi_wrap_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dsi: wrapper read of 0x%02" HWADDR_PRIx
                      ": no register\n", off);
        return 0;
    }
    if (off == DSI_WRAP_ASF_STATUS) {
        /*
         * HW-VERIFY(dsi): DSI_DSI_0_ASF_STATUS shows the DSI's ASF_INT_RAW_STATUS (same seven bits, same order, mask not applied); TI: sheet 101 names the same seven errors (SRAM_CORR_ERR ... INTEGRITY_ERR), read-only, silent on the source; check: mw.l 0x0480020C 1 and read 0x04710010: 1 means raw (also with 0x04800208 = 0x7F, the reset mask)
         */
        return s->regs[DSI_ASF_INT_RAW_STATUS / 4];
    }
    return s->wrap_regs[off / 4] & ~r->wo;
}

static void dsi_wrap_write(void *opaque, hwaddr off, uint64_t val,
                           unsigned size)
{
    TIJ784S4DsiState *s = opaque;
    const TIJ784S4DsiReg *r = dsi_find(ti_dsi_wrap_regs,
                                       ARRAY_SIZE(ti_dsi_wrap_regs), off);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-j784s4-dsi: wrapper write of 0x%02" HWADDR_PRIx
                      ": no register\n", off);
        return;
    }
    s->wrap_regs[off / 4] = dsi_reg_write(r, s->wrap_regs[off / 4], val);
}

static const MemoryRegionOps dsi_wrap_ops = {
    .read = dsi_wrap_read,
    .write = dsi_wrap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void dsi_reset(DeviceState *dev)
{
    TIJ784S4DsiState *s = TI_J784S4_DSI(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memset(s->wrap_regs, 0, sizeof(s->wrap_regs));
    dsi_reset_regs(s->regs, ti_dsi_regs, ARRAY_SIZE(ti_dsi_regs));
    dsi_reset_regs(s->wrap_regs, ti_dsi_wrap_regs,
                   ARRAY_SIZE(ti_dsi_wrap_regs));
    /* sample the inputs without an edge: the D-PHY may reset after us */
    s->main_sts_q = dsi_main_sts(s);
    s->direct_cmd_nat = 0;
    dsi_update_irq(s);
    dsi_update_asf(s);
}

static void dsi_init(Object *obj)
{
    TIJ784S4DsiState *s = TI_J784S4_DSI(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &dsi_ops, s, "ti-j784s4-dsi",
                          TI_DSI_WINDOW);
    memory_region_init_io(&s->wrap, obj, &dsi_wrap_ops, s,
                          "ti-j784s4-dsi-wrap", TI_DSI_WRAP_WINDOW);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_mmio(sbd, &s->wrap);
    sysbus_init_irq(sbd, &s->irq);           /* TI_DSI_IRQ_FUNC */
    sysbus_init_irq(sbd, &s->irq_fatal);     /* TI_DSI_IRQ_FATAL */
    sysbus_init_irq(sbd, &s->irq_nonfatal);  /* TI_DSI_IRQ_NONFATAL */
}

static void dsi_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4DsiState *s = TI_J784S4_DSI(dev);

    if (s->dphy) {
        if (s->dphy->notify) {
            error_setg(errp, "ti-j784s4-dsi: the D-PHY has a DSI already");
            return;
        }
        s->dphy->notify = dsi_dphy_notify;
        s->dphy->notify_opaque = s;
    }
}

static const VMStateDescription vmstate_dsi = {
    .name = TYPE_TI_J784S4_DSI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIJ784S4DsiState, TI_DSI_REG_WORDS),
        VMSTATE_UINT32_ARRAY(wrap_regs, TIJ784S4DsiState,
                             TI_DSI_WRAP_REG_WORDS),
        VMSTATE_UINT32(main_sts_q, TIJ784S4DsiState),
        VMSTATE_UINT32(direct_cmd_nat, TIJ784S4DsiState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property dsi_props[] = {
    DEFINE_PROP_LINK("dphy", TIJ784S4DsiState, dphy, TYPE_TI_J784S4_DPHY_TX,
                     TIJ784S4DphyTxState *),
};

static void dsi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = dsi_realize;
    device_class_set_legacy_reset(dc, dsi_reset);
    device_class_set_props(dc, dsi_props);
    dc->vmsd = &vmstate_dsi;
    dc->desc = "TI J784S4 DSS_DSI (Cadence DSI TX + TI wrapper)";
}

static const TypeInfo ti_j784s4_dsi_types[] = {
    {
        .name = TYPE_TI_J784S4_DPHY_TX,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4DphyTxState),
        .instance_init = dphy_tx_init,
        .class_init = dphy_tx_class_init,
    }, {
        .name = TYPE_TI_J784S4_DSI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4DsiState),
        .instance_init = dsi_init,
        .class_init = dsi_class_init,
    },
};

DEFINE_TYPES(ti_j784s4_dsi_types)
