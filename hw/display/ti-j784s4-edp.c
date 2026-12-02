/*
 * TI J784S4 DSS_EDP0 around the Cadence MHDP8546 core: TI's INTG_CFG_VP
 * wrapper (0x04f40000), the MHDPTX secure APB register file SAPB
 * (0x04f48000) and the APB banks past the DPTX PHY registers (0x0a030a40
 * up: the MHDPTX ASF fault reporting and the DSC encoder).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI's J784S4 register workbook 20250808, sheet 102_DSS_EDP0
 *   (regions DSS_EDP_INTG_CFG_VP, DSS_EDP_V2A_S_CORE_VP_REGS_SAPB and
 *   DSS_EDP_V2A_CORE_VP_REGS_APB from 0x30a40): offsets, resets and R/W
 *   masks generated into ti-j784s4-edp-regs.c.inc; the behaviours below from the same sheet's
 *   field text and TRM SPRUJ52E 12.6.5.2.2 (secure video), 12.6.5.7
 *   (Tables 12-452 EDP_INTR, 12-453 EDP_INTR_ASF) and 12.6.5.9.1.1 (word
 *   access only on APB and SAPB). Interrupt lines: appendix 002
 *   (DSS_EDP0_INTR_OUT_1-3 GIC SPI_IN 647-649, INTR_ASF_OUT_0-3 ESM0
 *   230-233). Limits: docs/j784s4/blocks/dss/model.md.
 *
 * Behaviour
 * ---------
 * - INTG_CFG_VP: REVISION read-only; DPTX_IPCFG APB_SECURE_REG_BLOCK_EN
 *   closes the MHDP's firmware memories (IRAM, DRAM) to the APB;
 *   DPTX_VIF_CONN_STATUS VIF_n = DPISECURE of the DPI that DPTX_SRC_CFG
 *   VIF_n_SEL picks (vif_n: dpi_n or dpi_n+2, GPIO inputs "dpi-secure")
 *   and not DPTX_VIF_SECURE_MODE_CFG VIF_n; PHY_CLK_STATUS VALID is the
 *   "phy-clk-valid" input. The clock enables (FW_MEM_CLK_EN, ECC_MEM_CFG,
 *   DPTX_DSC_CFG, the VIF/AIF enables) are stored: no clock gating.
 * - SAPB: the secure twin of the MHDP's APB_CFG block. Its "Not used"
 *   fields are stored; KEEP_ALIVE_S reads the firmware's counter of the
 *   MHDP; the secure mailbox takes 32 bytes that no firmware serves (the
 *   firmware stand-in does no HDCP): MAILBOX_FULL_ADDR_S and
 *   MAILBOX_INT_STATUS_S full then, EMPTY_S always 1; APB_STATUS_S bit 0
 *   = MAILBOX_INT_STATUS_S & ~MAILBOX_INT_MASK_S, & ~APB_INT_MASK_S to
 *   EDP_INTR[1] (SIRQ).
 * - ASF: RAW_STATUS holds the faults (set by ASF_INT_TEST), INT_STATUS =
 *   RAW & ~INT_MASK, a write of 1 to either clears the bit in both;
 *   FATAL_NONFATAL_SELECT routes each to EDP_INTR_ASF[0] (fatal) or [1];
 *   the TRANS_TO and PROTOCOL fault statuses are write-1-to-clear,
 *   SRAM_FAULT_STATUS clears on any write; no fault source sets them.
 * - DSC: ENCn_INT_STAT set by a 0 to 1 of ENCn_INT_TEST, cleared by
 *   ENCn_INT_CLR (reads 0: self-clearing); STAT & ENCn_INT_MASK (enable)
 *   to EDP_INTR[2 + n]. ENC_ASF_INT_STAT the same with ENC_ASF_INT_TEST /
 *   _CLR / _MASK, to EDP_INTR_ASF[2] (uncorrected bits 1-3, 5-8) and [3]
 *   (corrected bits 0, 4); a non-zero ENCn_ASF_CSR_CHK_TEST (a corrupted
 *   expected CRC) raises ASF_CSR_ERR. No encoding: the configuration is
 *   stored, the status registers keep their resets.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/display/ti-j784s4-edp.h"
#include "migration/vmstate.h"

typedef struct TIJ784S4EdpReg {
    uint32_t off;
    uint32_t reset;
    uint32_t wmask;
    const char *name;
} TIJ784S4EdpReg;

#include "ti-j784s4-edp-regs.c.inc"

/* INTG_CFG_VP */
#define A_INTG_DPTX_IPCFG           0x04
#define   IPCFG_APB_SECURE_BLOCK    BIT(0)
#define A_INTG_DPTX_SRC_CFG         0x10
#define A_INTG_VIF_SECURE_MODE      0x14
#define A_INTG_VIF_CONN_STATUS      0x18
#define A_INTG_PHY_CLK_STATUS       0x1c

/* SAPB */
#define A_SAPB_MAILBOX_FULL         0x08
#define A_SAPB_MAILBOX_EMPTY        0x0c
#define A_SAPB_MAILBOX0_WR_DATA     0x10
#define A_SAPB_MAILBOX0_RD_DATA     0x14
#define A_SAPB_KEEP_ALIVE           0x18
#define A_SAPB_MAILBOX_INT_MASK     0x34
#define A_SAPB_MAILBOX_INT_STATUS   0x38
#define   SAPB_MB_INT_FULL          BIT(1)
#define A_SAPB_APB_INT_MASK         0x6c
#define A_SAPB_APB_STATUS           0x70
#define MHDP_A_KEEP_ALIVE           0x18    /* the MHDP's APB_CFG twin */

/* APB banks from 0x30a40 (offsets from the APB base) */
#define A_ASF_INT_STATUS            0x30b00
#define A_ASF_INT_RAW_STATUS        0x30b04
#define A_ASF_INT_MASK              0x30b08
#define A_ASF_INT_TEST              0x30b0c
#define A_ASF_FATAL_SELECT          0x30b10
#define   ASF_INT_ALL               0x7f
#define A_ASF_SRAM_FAULT_STATUS     0x30b28
#define A_ASF_TRANS_TO_FAULT_STATUS 0x30b38
#define A_ASF_PROTOCOL_FAULT_STATUS 0x30b44
#define A_ENC_INT_STAT(n)           (0x30dcc + 0x100 * (n))
#define A_ENC_INT_CLR(n)            (0x30dd0 + 0x100 * (n))
#define A_ENC_INT_MASK(n)           (0x30dd4 + 0x100 * (n))
#define A_ENC_INT_TEST(n)           (0x30dd8 + 0x100 * (n))
#define   ENC_INT_ALL               0x7ff
#define A_ENC_ASF_INT_STAT          0x30f00
#define A_ENC_ASF_INT_MASK          0x30f04
#define A_ENC_ASF_INT_CLR           0x30f08
#define A_ENC_ASF_INT_TEST          0x30f0c
#define   ENC_ASF_ALL               0x1ff
#define   ENC_ASF_CORR              0x011   /* ENCn_ASF_SRAM_CORR_ERR */
#define   ENC_ASF_CSR_ERR           BIT(8)
#define A_ENC_ASF_CSR_CHK_TEST(n)   (0x30f30 + 4 * (n))

#define EXT(off)   (s->ext[((off) - TI_J784S4_EDP_EXT_BASE) / 4])
#define SAPB(off)  (s->sapb[(off) / 4])
#define INTG(off)  (s->intg[(off) / 4])

static uint32_t edp_sapb_status(TIJ784S4EdpState *s)
{
    return (SAPB(A_SAPB_MAILBOX_INT_STATUS) &
            ~SAPB(A_SAPB_MAILBOX_INT_MASK) & 3) ? 1 : 0;
}

static uint32_t edp_asf_status(TIJ784S4EdpState *s)
{
    return EXT(A_ASF_INT_RAW_STATUS) & ~EXT(A_ASF_INT_MASK) & ASF_INT_ALL;
}

static void edp_update_irq(TIJ784S4EdpState *s)
{
    uint32_t asf = edp_asf_status(s);
    uint32_t sel = EXT(A_ASF_FATAL_SELECT);
    uint32_t enc_asf = EXT(A_ENC_ASF_INT_STAT) & EXT(A_ENC_ASF_INT_MASK) &
                       ENC_ASF_ALL;

    qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_SIRQ],
                 edp_sapb_status(s) & ~SAPB(A_SAPB_APB_INT_MASK) & 1);
    for (int n = 0; n < 2; n++) {
        qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_ENC0 + n],
                     (EXT(A_ENC_INT_STAT(n)) & EXT(A_ENC_INT_MASK(n)) &
                      ENC_INT_ALL) != 0);
    }
    qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_ASF0], (asf & sel) != 0);
    qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_ASF1], (asf & ~sel) != 0);
    qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_ASF2],
                 (enc_asf & ~ENC_ASF_CORR) != 0);
    qemu_set_irq(s->irq[TI_J784S4_EDP_IRQ_ASF3],
                 (enc_asf & ENC_ASF_CORR) != 0);
}

/* ---- INTG_CFG_VP ---- */

static uint32_t edp_vif_conn_status(TIJ784S4EdpState *s)
{
    uint32_t src = INTG(A_INTG_DPTX_SRC_CFG);
    uint32_t sec = INTG(A_INTG_VIF_SECURE_MODE);
    uint32_t v = 0;

    for (int n = 0; n < 4; n++) {
        /* VIF_n_SEL (bit 4 + n): vif_n takes dpi_n (0) or dpi_n+2 (1) */
        int dpi = n + ((src >> (4 + n)) & 1) * 2;

        if (s->dpi_secure[dpi] && !(sec & BIT(n))) {
            v |= BIT(n);
        }
    }
    return v;
}

static uint64_t edp_intg_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    uint32_t i = off / 4;

    if (!s->intg_known[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: INTG_CFG_VP read of "
                      "reserved 0x%02" HWADDR_PRIx "\n", off);
        return 0;
    }
    switch (off) {
    case A_INTG_VIF_CONN_STATUS:
        return edp_vif_conn_status(s);
    case A_INTG_PHY_CLK_STATUS:
        return s->phy_clk_valid;
    }
    return s->intg[i];
}

static void edp_intg_write(void *opaque, hwaddr off, uint64_t val,
                           unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    uint32_t i = off / 4;

    if (!s->intg_known[i] || !s->intg_wmask[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: INTG_CFG_VP write 0x%"
                      PRIx64 " to %s 0x%02" HWADDR_PRIx "\n", val,
                      s->intg_known[i] ? "read-only" : "reserved", off);
        return;
    }
    s->intg[i] = (s->intg[i] & ~s->intg_wmask[i]) | (val & s->intg_wmask[i]);
    if (off == A_INTG_DPTX_IPCFG && s->mhdp) {
        cdns_mhdp8546_set_fw_mem_block(s->mhdp,
                                       s->intg[i] & IPCFG_APB_SECURE_BLOCK);
    }
}

static const MemoryRegionOps edp_intg_ops = {
    .read = edp_intg_read,
    .write = edp_intg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- SAPB ---- */

/* HW-VERIFY(dp): KEEP_ALIVE_S counts with the MHDP's KEEP_ALIVE_P (bits 7:0 of the same firmware loop counter); TI: sheet 102 KEEP_ALIVE_S and KEEP_ALIVE_P each "incremented by 0x1 with every FW kernel loop", whether the firmware updates the secure copy as well is not stated; check: with TI's firmware running read 0x0A000018 and 0x04F48018 back to back: equal (mod 100h) as modelled, 0 for the SAPB copy if not */
static uint64_t edp_sapb_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    uint32_t i = off / 4;
    uint32_t v;

    if (!s->sapb_known[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: SAPB read of "
                      "reserved 0x%02" HWADDR_PRIx "\n", off);
        return 0;
    }
    switch (off) {
    case A_SAPB_MAILBOX_FULL:
        return s->sapb_tx_count >= TI_J784S4_EDP_SAPB_DEPTH;
    case A_SAPB_MAILBOX_EMPTY:
        return 1;
    case A_SAPB_MAILBOX0_RD_DATA:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: read of an empty "
                      "secure mailbox\n");
        return 0;
    case A_SAPB_KEEP_ALIVE:
        return s->mhdp ? s->mhdp->regs[MHDP_A_KEEP_ALIVE / 4] & 0xff : 0;
    case A_SAPB_MAILBOX_INT_STATUS:
        v = s->sapb[i];
        s->sapb[i] = 0;
        edp_update_irq(s);
        return v;
    case A_SAPB_APB_STATUS:
        return edp_sapb_status(s);
    }
    return s->sapb[i];
}

/* HW-VERIFY(dp): the secure mailbox holds 32 bytes like the APB one and, with no HDCP firmware behind it, never drains: MAILBOX_FULL_ADDR_S and MAILBOX_INT_STATUS_S MAILBOX_FULL_INT_STATUS at the 32nd byte, MAILBOX_EMPTY_ADDR_S stays 1, a 33rd byte is dropped; TI: sheet 102 region SAPB gives the registers, its depth and what the firmware does with secure messages are not stated (TRM 12.6.5.9.1.8 HDCP); check: with the MHDP uCPU held (0x0A000000 APB_CTRL_P = 8), write 32 bytes to 0x04F48010 (MAILBOX0_WR_DATA_S) and read 0x04F48008 after 31 (0) and 32 (1) */
static void edp_sapb_write(void *opaque, hwaddr off, uint64_t val,
                           unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    uint32_t i = off / 4;

    if (!s->sapb_known[i] || !s->sapb_wmask[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: SAPB write 0x%" PRIx64
                      " to %s 0x%02" HWADDR_PRIx "\n", val,
                      s->sapb_known[i] ? "read-only" : "reserved", off);
        return;
    }
    s->sapb[i] = (s->sapb[i] & ~s->sapb_wmask[i]) | (val & s->sapb_wmask[i]);
    if (off == A_SAPB_MAILBOX0_WR_DATA) {
        if (s->sapb_tx_count >= TI_J784S4_EDP_SAPB_DEPTH) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: write to a full "
                          "secure mailbox dropped\n");
            return;
        }
        if (!s->sapb_tx_count) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-edp: the secure mailbox "
                          "(HDCP) has no firmware behind it\n");
        }
        if (++s->sapb_tx_count == TI_J784S4_EDP_SAPB_DEPTH) {
            SAPB(A_SAPB_MAILBOX_INT_STATUS) |= SAPB_MB_INT_FULL;
        }
    }
    edp_update_irq(s);
}

static const MemoryRegionOps edp_sapb_ops = {
    .read = edp_sapb_read,
    .write = edp_sapb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* TRM 12.6.5.9.1.1 note 2: word access only, else a bus error */
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- ASF and DSC (APB 0x30a40 up) ---- */

static uint64_t edp_ext_read(void *opaque, hwaddr addr, unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    hwaddr off = addr + TI_J784S4_EDP_EXT_BASE;
    uint32_t i = addr / 4;

    if (i >= TI_J784S4_EDP_EXT_WORDS || !s->ext_known[i]) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-edp: read of APB 0x%05"
                      HWADDR_PRIx " not modelled\n", off);
        return 0;
    }
    switch (off) {
    case A_ASF_INT_STATUS:
        return edp_asf_status(s);
    case A_ENC_INT_CLR(0):
    case A_ENC_INT_CLR(1):
        return 0;                   /* self-clearing */
    }
    return s->ext[i];
}

/* HW-VERIFY(dp): a write to ASF_INT_STATUS or ASF_INT_RAW_STATUS clears in both only the bits written as 1; TI: sheet 102 ASF_INT_STATUS / ASF_INT_RAW_STATUS "writing to either raw or masked status registers, clear both registers", per bit or the whole register not stated; check: write 0x0A030B0C (ASF_INT_TEST) = 41h, then 0x0A030B04 = 1, read 0x0A030B04: 40h means per bit as modelled, 0 means the whole register */
/* HW-VERIFY(dp): ASF_INT_TEST reads back the last value written, and every write of a 1 sets that raw status bit (no 0-to-1 edge needed, unlike the DSC ENCn_INT_TEST / ENC_ASF_INT_TEST, where TI asks for one); TI: sheet 102 ASF_INT_TEST "write one to individual bit to trigger single event", readback and repeated writes not stated; check: write 0x0A030B0C = 4, then 0x0A030B04 = 4 (clear), 0x0A030B0C = 4 again, read 0x0A030B04 (4h as modelled) and 0x0A030B0C (4h) */
/* HW-VERIFY(dp): ENC_ASF_INT_STAT_P is read-only in every bit, set by ENC_ASF_INT_TEST_P and the CSR check, cleared by ENC_ASF_INT_CLR_P; TI: sheet 102 marks bit 1 (ENC0_ASF_SRAM_UNCORR_ERR) R/W and the other eight R, TRM Table 12-453 gives _CLR_P as its clear register; check: write 0x0A030F00 = 2, read it: 0 means read-only as modelled */
/* HW-VERIFY(dp): a non-zero write to ENCn_ASF_CSR_CHK_TEST_P (an expected-CRC bit corrupted) sets ENC_ASF_INT_STAT_P ASF_CSR_ERR at once, also with the encoder idle; TI: sheet 102 ENCn_ASF_CSR_CHK_TEST_P "each bit of the expected CRC can be corrupted separately", when the CSR CRC is compared and that a mismatch is ASF_CSR_ERR are not stated; check: write 0x0A030F04 (ENC_ASF_INT_MASK_P) = 1FFh and 0x0A030F30 = 1, read 0x0A030F00 (100h as modelled) and ESM0 event 232 */
static void edp_ext_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    TIJ784S4EdpState *s = opaque;
    hwaddr off = addr + TI_J784S4_EDP_EXT_BASE;
    uint32_t i = addr / 4;
    uint32_t old, rising;

    if (i >= TI_J784S4_EDP_EXT_WORDS || !s->ext_known[i]) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-edp: write 0x%" PRIx64 " to APB "
                      "0x%05" HWADDR_PRIx " not modelled\n", val, off);
        return;
    }
    if (!s->ext_wmask[i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: write 0x%" PRIx64
                      " to read-only APB 0x%05" HWADDR_PRIx "\n", val, off);
        return;
    }
    old = s->ext[i];
    switch (off) {
    case A_ASF_INT_STATUS:
    case A_ASF_INT_RAW_STATUS:
        EXT(A_ASF_INT_RAW_STATUS) &= ~(val & ASF_INT_ALL);
        break;
    case A_ASF_INT_TEST:
        s->ext[i] = val & ASF_INT_ALL;
        EXT(A_ASF_INT_RAW_STATUS) |= val & ASF_INT_ALL;
        break;
    case A_ASF_SRAM_FAULT_STATUS:
        s->ext[i] = 0;              /* "clears when software writes" */
        break;
    case A_ASF_TRANS_TO_FAULT_STATUS:
    case A_ASF_PROTOCOL_FAULT_STATUS:
        s->ext[i] &= ~(val & s->ext_wmask[i]);
        break;
    case A_ENC_INT_CLR(0):
    case A_ENC_INT_CLR(1):
        EXT(off - 4) &= ~(val & ENC_INT_ALL);   /* ENCn_INT_STAT */
        break;
    case A_ENC_INT_TEST(0):
    case A_ENC_INT_TEST(1):
        s->ext[i] = val & ENC_INT_ALL;
        rising = s->ext[i] & ~old;
        EXT(off - 0xc) |= rising;               /* ENCn_INT_STAT */
        break;
    case A_ENC_ASF_INT_CLR:
        s->ext[i] = val & ENC_ASF_ALL;
        EXT(A_ENC_ASF_INT_STAT) &= ~s->ext[i];
        break;
    case A_ENC_ASF_INT_TEST:
        s->ext[i] = val & ENC_ASF_ALL;
        rising = s->ext[i] & ~old;
        EXT(A_ENC_ASF_INT_STAT) |= rising;
        break;
    case A_ENC_ASF_CSR_CHK_TEST(0):
    case A_ENC_ASF_CSR_CHK_TEST(1):
        s->ext[i] = val & s->ext_wmask[i];
        if (s->ext[i]) {
            EXT(A_ENC_ASF_INT_STAT) |= ENC_ASF_CSR_ERR;
        }
        break;
    case A_ENC_ASF_INT_STAT:
        /* the sheet marks bit 1 R/W, the rest R: a status, kept read-only */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-edp: write 0x%" PRIx64
                      " to ENC_ASF_INT_STAT ignored\n", val);
        break;
    default:
        s->ext[i] = (old & ~s->ext_wmask[i]) | (val & s->ext_wmask[i]);
    }
    edp_update_irq(s);
}

static const MemoryRegionOps edp_ext_ops = {
    .read = edp_ext_read,
    .write = edp_ext_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* ---- inputs ---- */

static void edp_dpi_secure(void *opaque, int n, int level)
{
    TIJ784S4EdpState *s = opaque;

    s->dpi_secure[n] = level;
}

static void edp_phy_clk_valid(void *opaque, int n, int level)
{
    TIJ784S4EdpState *s = opaque;

    s->phy_clk_valid = level;
}

/* ---- QOM ---- */

static void edp_fill(const TIJ784S4EdpReg *t, unsigned n, uint32_t base,
                     unsigned words, uint32_t *reset, uint32_t *wmask,
                     bool *known)
{
    for (unsigned r = 0; r < n; r++) {
        uint32_t i = (t[r].off - base) / 4;

        assert(i < words);
        known[i] = true;
        reset[i] = t[r].reset;
        wmask[i] = t[r].wmask;
    }
}

/* HW-VERIFY(dp): a DSS_EDP0 module reset (LPSC 51) also resets the INTG_CFG_VP wrapper, the SAPB and the ASF/DSC banks to the sheet's resets; TI: TRM 12.6.5.6 "one synchronous active-low reset resets the whole EDP", which reset domain the wrapper's registers are in is not stated; check: write 0x0A030B08 (ASF_INT_MASK) = 0 and 0x04F40014 (DPTX_VIF_SECURE_MODE_CFG) = 0xF, cycle LPSC 51 off and on, read both: 7Fh and 0 mean the model is right */
static void edp_reset_hold(Object *obj, ResetType type)
{
    TIJ784S4EdpState *s = TI_J784S4_EDP(obj);

    memcpy(s->intg, s->intg_reset, sizeof(s->intg));
    memcpy(s->sapb, s->sapb_reset, sizeof(s->sapb));
    memcpy(s->ext, s->ext_reset, sizeof(s->ext));
    s->sapb_tx_count = 0;
    if (s->mhdp) {
        cdns_mhdp8546_set_fw_mem_block(s->mhdp, false);
    }
    edp_update_irq(s);
}

static void edp_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4EdpState *s = TI_J784S4_EDP(dev);

    edp_fill(edp_intg_regs, ARRAY_SIZE(edp_intg_regs), 0,
             TI_J784S4_EDP_INTG_WORDS, s->intg_reset, s->intg_wmask,
             s->intg_known);
    edp_fill(edp_sapb_regs, ARRAY_SIZE(edp_sapb_regs), 0,
             TI_J784S4_EDP_SAPB_WORDS, s->sapb_reset, s->sapb_wmask,
             s->sapb_known);
    edp_fill(edp_ext_regs, ARRAY_SIZE(edp_ext_regs), TI_J784S4_EDP_EXT_BASE,
             TI_J784S4_EDP_EXT_WORDS, s->ext_reset, s->ext_wmask,
             s->ext_known);
}

static void edp_init(Object *obj)
{
    TIJ784S4EdpState *s = TI_J784S4_EDP(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->intg_mem, obj, &edp_intg_ops, s,
                          "ti-j784s4-edp.intg", TI_J784S4_EDP_INTG_SIZE);
    memory_region_init_io(&s->sapb_mem, obj, &edp_sapb_ops, s,
                          "ti-j784s4-edp.sapb", TI_J784S4_EDP_SAPB_SIZE);
    memory_region_init_io(&s->ext_mem, obj, &edp_ext_ops, s,
                          "ti-j784s4-edp.asf-dsc", TI_J784S4_EDP_EXT_SIZE);
    sysbus_init_mmio(sbd, &s->intg_mem);
    sysbus_init_mmio(sbd, &s->sapb_mem);
    sysbus_init_mmio(sbd, &s->ext_mem);
    for (int i = 0; i < TI_J784S4_EDP_NUM_IRQ; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
    }
    qdev_init_gpio_in_named(DEVICE(obj), edp_dpi_secure, "dpi-secure",
                            TI_J784S4_EDP_NUM_DPI);
    qdev_init_gpio_in_named(DEVICE(obj), edp_phy_clk_valid, "phy-clk-valid",
                            1);
}

static int edp_post_load(void *opaque, int version_id)
{
    TIJ784S4EdpState *s = opaque;

    if (s->mhdp) {
        cdns_mhdp8546_set_fw_mem_block(s->mhdp, INTG(A_INTG_DPTX_IPCFG) &
                                       IPCFG_APB_SECURE_BLOCK);
    }
    return 0;
}

static const VMStateDescription vmstate_edp = {
    .name = TYPE_TI_J784S4_EDP,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = edp_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(intg, TIJ784S4EdpState,
                             TI_J784S4_EDP_INTG_WORDS),
        VMSTATE_UINT32_ARRAY(sapb, TIJ784S4EdpState,
                             TI_J784S4_EDP_SAPB_WORDS),
        VMSTATE_UINT32_ARRAY(ext, TIJ784S4EdpState, TI_J784S4_EDP_EXT_WORDS),
        VMSTATE_UINT32(sapb_tx_count, TIJ784S4EdpState),
        VMSTATE_BOOL_ARRAY(dpi_secure, TIJ784S4EdpState,
                           TI_J784S4_EDP_NUM_DPI),
        VMSTATE_BOOL(phy_clk_valid, TIJ784S4EdpState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property edp_properties[] = {
    DEFINE_PROP_LINK("mhdp", TIJ784S4EdpState, mhdp, TYPE_CDNS_MHDP8546,
                     CdnsMhdpState *),
};

static void edp_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = edp_realize;
    dc->vmsd = &vmstate_edp;
    dc->desc = "TI J784S4 DSS_EDP0 wrapper, SAPB, ASF and DSC registers";
    device_class_set_props(dc, edp_properties);
    rc->phases.hold = edp_reset_hold;
}

static const TypeInfo edp_types[] = {
    {
        .name = TYPE_TI_J784S4_EDP,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4EdpState),
        .instance_init = edp_init,
        .class_init = edp_class_init,
    },
};

DEFINE_TYPES(edp_types)
