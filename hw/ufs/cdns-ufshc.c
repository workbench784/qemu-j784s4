/*
 * Cadence UFS host controller (UFSHCI 2.1) and TI's J721E-family UFS
 * subsystem wrapper, as on TI's J784S4 (UFS0)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Built from TI's J784S4 TRM (SPRUJ52E) 12.3.7 (UFS Interface: 12.3.7.4.1.2
 * host controller initialization, 12.3.7.4.1.3 HCE bit, 12.3.7.4.3 PHY
 * programming) and TI's register workbook J784S4_Registers_Public_20250808
 * sheet 244_UFS0 (regions UFS_SYSCFG_SS_CFG 0x04E80000 and
 * UFS_P2A_WRAP_CFG_VBP_UFSHCI 0x04E84000): reset values, access types and
 * write masks are the sheet's. Its drivers: TI's Linux 11.02.18
 * drivers/ufs/host/ti-j721e-ufs.c (the wrapper), cdns-pltfrm.c
 * ("cdns,ufshc-m31-16nm") and drivers/ufs/core/ufshcd.c.
 *
 * Step 1 of the UFS work: the host controller with no UFS device on its
 * link (no device is modelled yet). TI's EVM dtb (SDK 11.02.02.05
 * k3-j784s4-evm.dtb) enables ufs-wrapper@4e80000 and its child
 * ufs@4e84000, so TI's Linux probes both.
 *
 * ti-j721e-ufs-ss (UFS_SYSCFG_SS_CFG, 0x100): PID (68556100h, read only)
 * and SS_CTRL (bits 5:0 R/W). SS_CTRL bit 0 RST_N_PCS drives UFS0_RSTn to
 * the device (TRM 12.3.7.4.1.2 step 4): the GPIO out "rst-n-pcs".
 *
 * cdns-ufshc (UFS_P2A_WRAP_CFG_VBP_UFSHCI, 64 KiB window):
 * - UFSHCI registers 0x000-0x104 with the sheet's reset values: CAP
 *   1587031Fh (32 transfer slots, 8 task slots, 64-bit, auto-hibernate,
 *   crypto), VER 210h, SYSTHRTL, XCNF, XASB, LBMCFG, HCLKDIV, CCAP,
 *   CRYPTOCAP. Read-only fields read their reset value; R/W fields store.
 * - HCE (34h): a 0 -> 1 write starts the controller's own initialization
 *   (warm reset, DME_RESET, DME_ENABLE); HCE reads 0 during it and 1 after
 *   it (TRM 12.3.7.4.1.2 steps 5-6, sheet HCE), then HCS.UCRDY is 1. A 0
 *   write disables the controller at once: the UTP and UIC state (IS, HCS,
 *   the doorbells and run/stop registers, UIC error codes, the local DME
 *   attributes) go back to reset; CAP and the configuration registers
 *   stay.
 * - IS (20h) R/W1TC, IE (24h) R/W; the interrupt line is (IS & IE) != 0.
 * - UIC commands (UICCMD 90h, arguments 94h-9Ch): with HCS.UCRDY set a
 *   command completes at once: UICCMDARG2[7:0] holds the result, IS.UCCS
 *   is set. DME_GET / DME_SET read and store local attributes (a value
 *   never set reads 0); DME_RESET clears them; with no device on the link
 *   DME_LINKSTARTUP completes with GenericErrorCode FAILURE (01h) and
 *   HCS.DP stays 0 (TRM 12.3.7.4.1.2 steps 10-12), DME_PEER_GET/SET,
 *   DME_ENDPOINTRESET and DME_HIBERNATE_ENTER/EXIT fail the same way;
 *   DME_ENABLE ("Not permitted" in the sheet) and reserved opcodes
 *   complete with FAILURE and a guest error.
 * - Transfer and task lists (50h-80h): base addresses, run/stop, doorbells
 *   (R/W1TS), clear registers (a 0 bit frees the slot) and UTRLCNR
 *   (R/W1TC) are stored. No request runs: there is no device and HCS's
 *   UTRLRDY / UTMRLRDY stay 0.
 * - Crypto configuration 500h-5FCh (two slots of 80h, CCAP.CFGC 1): key
 *   words (0-3 of a slot) are write-only and read 0, CRYPTOCFG16 (CFGE,
 *   CAPIDX, DUSIZE) and 17 (VSB) store. No data is encrypted.
 * - ASF safety block 1000h-1058h: INT_STATUS = RAW_STATUS & ~INT_MASK; a
 *   W1TC write to either clears both; INT_TEST sets the raw bits; each
 *   pending status bit drives asf_int_fatal or asf_int_nonfatal by
 *   FATAL_NONFATAL_SELECT (GPIO outs "asf-int", 0 nonfatal, 1 fatal: ESM0
 *   inputs 94 and 95). The fault status registers are R/W1TC and the fault
 *   masks R/W; nothing in the model raises a fault by itself.
 * - M-PHY block 1100h-1190h: MAG_NUM 5040Ah and MPHY_DEBUG_OUT 60h read
 *   only, status registers read 0, configuration registers store all 32
 *   bits, the reserved fields included (sheet 244: MMIO_A, MISC,
 *   VCONTROL, BIST_CTRLPIN, SF_WD and XCFGD1-5/XCFGA1-13 are R/W in 31:0;
 *   cdns-pltfrm.c sets XCFGD1 bit 24, TRM 12.3.7.4.3).
 * Every other offset of the 64 KiB window reads 0 and is logged as
 * unimplemented.
 *
 * Not modelled (step 2 and later): a UFS device and its logical units,
 * UTP transfer and task request processing (UPIUs, PRDT DMA), interrupt
 * aggregation timing, auto-hibernate, inline encryption, the UniPro /
 * M-PHY layers beyond the DME commands above, the C-Port direct access
 * data path (CDA* registers store or read 0).
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/ufs/cdns-ufshc.h"

/* UFSHCI register offsets (sheet 244, UFS_P2A_WRAP_CFG_VBP_UFSHCI) */
#define R_CAP           0x000
#define R_VER           0x008
#define R_HCPID         0x010
#define R_HCMID         0x014
#define R_AHIT          0x018
#define R_IS            0x020
#define R_IE            0x024
#define R_HCS           0x030
#define R_HCE           0x034
#define R_UECPA         0x038
#define R_UECDME        0x048
#define R_UTRIACR       0x04c
#define R_UTRLBA        0x050
#define R_UTRLBAU       0x054
#define R_UTRLDBR       0x058
#define R_UTRLCLR       0x05c
#define R_UTRLRSR       0x060
#define R_UTRLCNR       0x064
#define R_UTMRLBA       0x070
#define R_UTMRLBAU      0x074
#define R_UTMRLDBR      0x078
#define R_UTMRLCLR      0x07c
#define R_UTMRLRSR      0x080
#define R_UICCMD        0x090
#define R_UICCMDARG1    0x094
#define R_UICCMDARG2    0x098
#define R_UICCMDARG3    0x09c
#define R_SYSTHRTL      0x0a0
#define R_RESPOL        0x0ac
#define R_OSYSR         0x0c4
#define R_XCNF          0x0c8
#define R_ADSIT         0x0cc
#define R_CDACFG        0x0d0
#define R_CDATX1        0x0d4
#define R_CDATX2        0x0d8
#define R_CDARX1        0x0dc
#define R_CDARX2        0x0e0
#define R_CDASTA        0x0e4
#define R_XASB          0x0e8
#define R_LBMCFG        0x0f0
#define R_LBMSTA        0x0f4
#define R_DBG           0x0f8
#define R_HCLKDIV       0x0fc
#define R_CCAP          0x100
#define R_CRYPTOCAP     0x104

#define CRYPTO_BASE     0x500
#define CRYPTO_END      0x600
#define ASF_BASE        0x1000
#define ASF_END         0x1060
#define MPHY_BASE       0x1100
#define MPHY_END        0x1194

/* ASF, offsets from 0x1000 */
#define A_INT_STATUS    0x00
#define A_INT_RAW       0x04
#define A_INT_MASK      0x08
#define A_INT_TEST      0x0c
#define A_FATAL_SEL     0x10
#define A_SRAM_CORR     0x20
#define A_SRAM_UNCORR   0x24
#define A_SRAM_STATS    0x28
#define A_TRANS_TO_CTRL 0x30
#define A_TRANS_TO_MASK 0x34
#define A_TRANS_TO_STAT 0x38
#define A_PROT_MASK     0x40
#define A_PROT_STAT     0x44
#define A_INTEG_INJ     0x58
#define ASF_INT_BITS    0x73

/* M-PHY, offsets from 0x1100 */
#define M_MAG_NUM       0x00
#define M_DEBUG_OUT     0x28
#define M_MMIO_A        0x38
#define M_XCFGD1        0x3c
#define M_MISC          0x84
#define M_VCONTROL      0x88
#define M_BIST_CTRLPIN  0x8c
#define M_SF_WD         0x90

/* IS bits */
#define IS_UCCS         BIT(10)
#define IS_MASK         0x71fff
/* HCS bits */
#define HCS_DP          BIT(0)
#define HCS_UTRLRDY     BIT(1)
#define HCS_UTMRLRDY    BIT(2)
#define HCS_UCRDY       BIT(3)
/* HCE bits */
#define HCE_HCE         BIT(0)
#define HCE_CGE         BIT(1)

/* UIC opcodes (sheet UICCMD CMDOP) */
#define DME_GET             0x01
#define DME_SET             0x02
#define DME_PEER_GET        0x03
#define DME_PEER_SET        0x04
#define DME_ENABLE          0x12
#define DME_RESET           0x14
#define DME_ENDPOINTRESET   0x15
#define DME_LINKSTARTUP     0x16
#define DME_HIBERNATE_ENTER 0x17
#define DME_HIBERNATE_EXIT  0x18

#define UIC_SUCCESS         0x00
#define UIC_FAILURE         0x01
/* ConfigResultCode PEER_COMMUNICATION_FAILURE (UniPro DME result codes) */
#define UIC_PEER_COMM_FAIL  0x08

/*
 * HW-VERIFY(ufs): the controller's own initialization after HCE 0 -> 1
 * (warm reset, DME_RESET, DME_ENABLE) takes 10 us of simulated time; TI:
 * TRM 12.3.7.4.1.2 step 5-6 and sheet HCE say HCE reads 0 during it and 1
 * after, no duration given; check: EVM, U-Boot, UFS0 powered: mw.l
 * 0x04e84034 1; md.l 0x04e84034 1 at once (0 expected) and after 1 ms (1)
 */
#define HCE_INIT_NS         10000

typedef struct UfsReg {
    uint16_t off;
    uint32_t reset;
    uint32_t rw;        /* R/W bits */
    uint32_t w1c;       /* R/W1TC bits */
} UfsReg;

/* Plain registers of 0x000-0x104: reset value, R/W and R/W1TC masks */
static const UfsReg ufshci_regs[] = {
    { R_CAP,        0x1587031f, 0,          0 },
    { R_VER,        0x00000210, 0,          0 },
    { R_HCPID,      0,          0,          0 },
    { R_HCMID,      0,          0,          0 },
    { R_AHIT,       0,          0x00001fff, 0 },
    { R_IE,         0,          IS_MASK,    0 },
    { R_HCS,        0,          0,          0 },
    { 0x038,        0,          0,          0 },    /* UECPA */
    { 0x03c,        0,          0,          0 },    /* UECDL */
    { 0x040,        0,          0,          0 },    /* UECN */
    { 0x044,        0,          0,          0 },    /* UECT */
    { R_UECDME,     0,          0,          0 },
    { R_UTRIACR,    0,          0x81001fff, 0 },
    { R_UTRLBA,     0,          0xfffffc00, 0 },
    { R_UTRLBAU,    0,          0xffffffff, 0 },
    { R_UTRLRSR,    0,          0x00000001, 0 },
    { R_UTRLCNR,    0,          0,          0xffffffff },
    { R_UTMRLBA,    0,          0xfffffc00, 0 },
    { R_UTMRLBAU,   0,          0xffffffff, 0 },
    { R_UTMRLRSR,   0,          0x00000001, 0 },
    { R_UICCMDARG1, 0,          0xffffffff, 0 },
    { R_UICCMDARG2, 0,          0xffffffff, 0 },
    { R_UICCMDARG3, 0,          0xffffffff, 0 },
    { R_SYSTHRTL,   0x00181200, 0x01ffffff, 0 },
    { R_RESPOL,     0,          0x00000001, 0 },
    { R_OSYSR,      0,          0,          0 },
    { R_XCNF,       0x00000004, 0x0003d4ff, 0 },
    { R_ADSIT,      0,          0x00001fff, 0 },
    { R_CDACFG,     0,          0x1001ff00, 0 },
    { R_CDATX1,     0,          0xffffffff, 0 },
    { R_CDATX2,     0,          0xffffffff, 0 },
    { R_CDARX1,     0,          0,          0 },
    { R_CDARX2,     0,          0,          0 },
    { R_CDASTA,     0,          0,          0 },
    { R_XASB,       0x00000302, 0x00003f3f, 0 },
    { R_LBMCFG,     0x00000800, 0x000fffff, 0 },
    { R_LBMSTA,     0,          0,          0 },
    { R_DBG,        0,          0,          0 },
    { R_HCLKDIV,    0x00000190, 0x0000ffff, 0 },
    { R_CCAP,       0x05000101, 0,          0 },
    { R_CRYPTOCAP,  0x00010802, 0,          0 },
};

static const UfsReg asf_regs[] = {
    { A_SRAM_CORR,     0,      0,          0 },
    { A_SRAM_UNCORR,   0,      0,          0 },
    { A_SRAM_STATS,    0,      0,          0xffffffff },
    { A_TRANS_TO_CTRL, 0,      0x8000ffff, 0 },
    { A_TRANS_TO_MASK, 0x7,    0x7,        0 },
    { A_TRANS_TO_STAT, 0,      0,          0x7 },
    { A_PROT_MASK,     0xfff,  0xfff,      0 },
    { A_PROT_STAT,     0,      0,          0xfff },
    { A_INTEG_INJ,     0,      0xffff,     0 },
};

static const UfsReg mphy_regs[] = {
    { M_MAG_NUM,      0x0005040a, 0,          0 },
    { M_DEBUG_OUT,    0x00000060, 0,          0 },
    /* sheet 244: every bit R/W, RES fields too ("reserved and RW") */
    { M_MMIO_A,       0,          0xffffffff, 0 },
    { M_MISC,         0,          0xffffffff, 0 },
    { M_VCONTROL,     0,          0xffffffff, 0 },
    { M_BIST_CTRLPIN, 0,          0xffffffff, 0 },
    { M_SF_WD,        0,          0xffffffff, 0 },
};

static const UfsReg *ufs_find(const UfsReg *t, size_t n, hwaddr off)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].off == off) {
            return &t[i];
        }
    }
    return NULL;
}

static void cdns_ufshc_update_irq(CdnsUfshcState *s)
{
    uint32_t st = s->asf[A_INT_STATUS / 4];
    uint32_t fatal = s->asf[A_FATAL_SEL / 4];

    qemu_set_irq(s->irq, !!(s->hci[R_IS / 4] & s->hci[R_IE / 4]));
    qemu_set_irq(s->asf_irq[0], !!(st & ~fatal));
    qemu_set_irq(s->asf_irq[1], !!(st & fatal));
}

static void cdns_ufshc_asf_raise(CdnsUfshcState *s, uint32_t bits)
{
    bits &= ASF_INT_BITS;
    s->asf[A_INT_RAW / 4] |= bits;
    s->asf[A_INT_STATUS / 4] |= bits & ~s->asf[A_INT_MASK / 4];
}

/* The UTP and UIC run state that HCE = 0 and the warm reset put back */
static void cdns_ufshc_hc_reset(CdnsUfshcState *s)
{
    s->hci[R_IS / 4] = 0;
    s->hci[R_HCS / 4] = 0;
    for (hwaddr o = R_UECPA; o <= R_UECDME; o += 4) {
        s->hci[o / 4] = 0;
    }
    s->hci[R_UTRLDBR / 4] = 0;
    s->hci[R_UTRLRSR / 4] = 0;
    s->hci[R_UTRLCNR / 4] = 0;
    s->hci[R_UTMRLDBR / 4] = 0;
    s->hci[R_UTMRLRSR / 4] = 0;
    s->hci[R_UICCMD / 4] = 0;
    s->dme_used = 0;
    s->link_up = false;
}

static void cdns_ufshc_hce_done(void *opaque)
{
    CdnsUfshcState *s = opaque;

    s->hce_pending = false;
    s->hci[R_HCE / 4] |= HCE_HCE;
    s->hci[R_HCS / 4] |= HCS_UCRDY;
    cdns_ufshc_update_irq(s);
}

static bool dme_lookup(CdnsUfshcState *s, uint32_t key, uint32_t *idx)
{
    for (uint32_t i = 0; i < s->dme_used; i++) {
        if (s->dme_key[i] == key) {
            *idx = i;
            return true;
        }
    }
    return false;
}

static void cdns_ufshc_uic_cmd(CdnsUfshcState *s, uint32_t op)
{
    uint32_t arg1 = s->hci[R_UICCMDARG1 / 4];
    uint32_t *arg2 = &s->hci[R_UICCMDARG2 / 4];
    uint32_t *arg3 = &s->hci[R_UICCMDARG3 / 4];
    uint32_t result = UIC_SUCCESS;
    uint32_t i;

    if (!(s->hci[R_HCS / 4] & HCS_UCRDY)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: UIC command 0x%02x while "
                      "HCS.UCRDY is 0: ignored\n", TYPE_CDNS_UFSHC, op);
        return;
    }

    switch (op) {
    case DME_GET:
        *arg3 = dme_lookup(s, arg1, &i) ? s->dme_val[i] : 0;
        break;
    case DME_SET:
        if (dme_lookup(s, arg1, &i)) {
            s->dme_val[i] = *arg3;
        } else if (s->dme_used < CDNS_UFSHC_DME_ATTRS) {
            s->dme_key[s->dme_used] = arg1;
            s->dme_val[s->dme_used++] = *arg3;
        } else {
            qemu_log_mask(LOG_UNIMP, "%s: DME_SET 0x%08x: attribute "
                          "store full, value dropped\n", TYPE_CDNS_UFSHC,
                          arg1);
        }
        break;
    case DME_RESET:
        s->dme_used = 0;
        s->link_up = false;
        s->hci[R_HCS / 4] &= ~(HCS_DP | HCS_UTRLRDY | HCS_UTMRLRDY);
        break;
    case DME_PEER_GET:
    case DME_PEER_SET:
        /*
         * HW-VERIFY(ufs): with no link a DME_PEER_GET/SET completes with
         * ConfigResultCode PEER_COMMUNICATION_FAILURE (08h) and UCCS; TI:
         * sheet UICCMDARG2 names ConfigResultCode only, no values; check:
         * EVM with no UFS device, U-Boot: after HCE reads 1 write
         * 0x04e84094 = 0x15600000, 0x04e84090 = 3, md.l 0x04e84098 1
         */
        result = UIC_PEER_COMM_FAIL;
        break;
    case DME_LINKSTARTUP:
        /*
         * HW-VERIFY(ufs): with no device on the link DME_LINKSTARTUP
         * completes at once with GenericErrorCode FAILURE (01h), sets
         * IS.UCCS, and HCS.DP stays 0 (ULLS never set); TI: TRM
         * 12.3.7.4.1.2 steps 10-12 (UCCS "independently from the
         * GenericErrorCode", DP set on SUCCESS, else resend after ULLS),
         * silent on the code and the time with no device; check: EVM
         * with the UFS device absent or held in reset (SS_CTRL bit 0 =
         * 0), U-Boot: HCE 1, mw.l 0x04e84090 0x16, md.l 0x04e84098 1 and
         * 0x04e84030 1, md.l 0x04e84020 1
         */
    case DME_ENDPOINTRESET:
    case DME_HIBERNATE_ENTER:
    case DME_HIBERNATE_EXIT:
        result = UIC_FAILURE;
        break;
    case DME_ENABLE:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: DME_ENABLE is not permitted "
                      "(sheet 244 UICCMD)\n", TYPE_CDNS_UFSHC);
        result = UIC_FAILURE;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: reserved UIC opcode 0x%02x\n",
                      TYPE_CDNS_UFSHC, op);
        result = UIC_FAILURE;
        break;
    }
    *arg2 = (*arg2 & ~0xffu) | result;
    s->hci[R_IS / 4] |= IS_UCCS;
    cdns_ufshc_update_irq(s);
}

static uint64_t cdns_ufshc_read(void *opaque, hwaddr addr, unsigned size)
{
    CdnsUfshcState *s = opaque;
    hwaddr off = addr & ~3ull;
    uint32_t v = 0;

    if (off < CDNS_UFSHC_HCI_WORDS * 4) {
        v = s->hci[off / 4];
    } else if (off >= CRYPTO_BASE && off < CRYPTO_END) {
        v = s->crypto[(off - CRYPTO_BASE) / 4];
    } else if (off >= ASF_BASE && off < ASF_END) {
        v = s->asf[(off - ASF_BASE) / 4];
    } else if (off >= MPHY_BASE && off < MPHY_END) {
        v = s->mphy[(off - MPHY_BASE) / 4];
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: read of unmodelled offset 0x%"
                      HWADDR_PRIx "\n", TYPE_CDNS_UFSHC, addr);
    }
    return extract32(v, (addr & 3) * 8, size * 8);
}

static void cdns_ufshc_write_hci(CdnsUfshcState *s, hwaddr off, uint32_t v)
{
    uint32_t *r = &s->hci[off / 4];
    const UfsReg *d;

    switch (off) {
    case R_IS:
        *r &= ~(v & IS_MASK);
        break;
    case R_HCE:
        s->hci[R_HCE / 4] = (s->hci[R_HCE / 4] & ~HCE_CGE) | (v & HCE_CGE);
        if (!(v & HCE_HCE)) {
            timer_del(s->hce_timer);
            s->hce_pending = false;
            s->hci[R_HCE / 4] &= ~HCE_HCE;
            cdns_ufshc_hc_reset(s);
        } else if (!(s->hci[R_HCE / 4] & HCE_HCE) && !s->hce_pending) {
            /* warm reset, DME_RESET, DME_ENABLE: HCE reads 0 meanwhile */
            cdns_ufshc_hc_reset(s);
            s->hce_pending = true;
            timer_mod(s->hce_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + HCE_INIT_NS);
        }
        break;
    case R_UTRLDBR:
        /*
         * HW-VERIFY(ufs): a doorbell bit set with run/stop 1 stays set
         * (no device: no request runs); bits written while UTRLRSR /
         * UTMRLRSR is 0 are dropped; TI: sheet UTRLDBR "shall only be set
         * when UTRLRSR is set to '1'", silent on what the HC does
         * otherwise; check: EVM with no device: HCE 1, mw.l 0x04e84058 1,
         * md.l 0x04e84058 1 (0 expected)
         */
        if (s->hci[R_UTRLRSR / 4] & 1) {
            *r |= v;
        }
        break;
    case R_UTMRLDBR:
        if (s->hci[R_UTMRLRSR / 4] & 1) {
            *r |= v & 0xff;
        }
        break;
    case R_UTRLCLR:
        s->hci[R_UTRLDBR / 4] &= v;
        break;
    case R_UTMRLCLR:
        s->hci[R_UTMRLDBR / 4] &= v | ~0xffu;
        break;
    case R_UTRLRSR:
    case R_UTMRLRSR:
        *r = v & 1;
        if (!(v & 1)) {
            s->hci[(off == R_UTRLRSR ? R_UTRLDBR : R_UTMRLDBR) / 4] = 0;
        }
        break;
    case R_UICCMD:
        *r = v & 0xff;
        cdns_ufshc_uic_cmd(s, v & 0xff);
        break;
    case R_UTRIACR:
        /* IACTH / IATOVAL take a write only with IAPWEN (sheet UTRIACR) */
        if (v & BIT(24)) {
            *r = v & 0x81001fff;
        } else {
            *r = (*r & 0x1fff) | (v & 0x81000000);
        }
        break;
    default:
        d = ufs_find(ufshci_regs, ARRAY_SIZE(ufshci_regs), off);
        if (!d) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to reserved "
                          "offset 0x%" HWADDR_PRIx "\n", TYPE_CDNS_UFSHC,
                          v, off);
            return;
        }
        *r = (*r & ~d->rw) | (v & d->rw);
        *r &= ~(v & d->w1c);
        break;
    }
    cdns_ufshc_update_irq(s);
}

static void cdns_ufshc_write_asf(CdnsUfshcState *s, hwaddr o, uint32_t v)
{
    const UfsReg *d;

    switch (o) {
    case A_INT_STATUS:
    case A_INT_RAW:
        /* A write to the raw or the masked status clears the bits in both */
        s->asf[A_INT_STATUS / 4] &= ~(v & ASF_INT_BITS);
        s->asf[A_INT_RAW / 4] &= ~(v & ASF_INT_BITS);
        break;
    case A_INT_MASK:
    case A_FATAL_SEL:
        s->asf[o / 4] = v & ASF_INT_BITS;
        break;
    case A_INT_TEST:
        /*
         * HW-VERIFY(ufs): ASF_INT_TEST reads 0 (fields W; the sheet's
         * reset 73h taken as the write side); TI: sheet 244 ASF_INT_TEST
         * reset 73h, fields W; check: EVM: md.l 0x04e8500c 1
         */
        cdns_ufshc_asf_raise(s, v);
        break;
    default:
        d = ufs_find(asf_regs, ARRAY_SIZE(asf_regs), o);
        if (!d) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08x to ASF reserved "
                          "offset 0x%" HWADDR_PRIx "\n", TYPE_CDNS_UFSHC,
                          v, ASF_BASE + o);
            return;
        }
        s->asf[o / 4] = (s->asf[o / 4] & ~d->rw) | (v & d->rw);
        s->asf[o / 4] &= ~(v & d->w1c);
        break;
    }
    cdns_ufshc_update_irq(s);
}

static void cdns_ufshc_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    CdnsUfshcState *s = opaque;
    hwaddr off = addr & ~3ull;
    uint32_t v = val;
    const UfsReg *d;

    if (size != 4 || (addr & 3)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte write at 0x%" HWADDR_PRIx
                      ": 32-bit registers, ignored\n", TYPE_CDNS_UFSHC, size,
                      addr);
        return;
    }
    if (off < CDNS_UFSHC_HCI_WORDS * 4) {
        cdns_ufshc_write_hci(s, off, v);
    } else if (off >= CRYPTO_BASE && off < CRYPTO_END) {
        uint32_t w = (off - CRYPTO_BASE) / 4 % 32;

        /* per slot: words 0-3 key (W, read 0), 16 CFGE/CAPIDX/DUSIZE, 17 */
        if (w == 16) {
            s->crypto[(off - CRYPTO_BASE) / 4] = v & 0x8000ffff;
        } else if (w == 17) {
            s->crypto[(off - CRYPTO_BASE) / 4] = v & 0xffff0000;
        }
    } else if (off >= ASF_BASE && off < ASF_END) {
        cdns_ufshc_write_asf(s, off - ASF_BASE, v);
    } else if (off >= MPHY_BASE && off < MPHY_END) {
        hwaddr o = off - MPHY_BASE;

        d = ufs_find(mphy_regs, ARRAY_SIZE(mphy_regs), o);
        if (o >= M_XCFGD1 && o < M_MISC) {
            /* MPHYCFG_XCFGD1-5, XCFGA1-13: 31:0 R/W */
            s->mphy[o / 4] = v;
        } else if (d) {
            s->mphy[o / 4] = (s->mphy[o / 4] & ~d->rw) | (v & d->rw);
        }
    } else {
        qemu_log_mask(LOG_UNIMP, "%s: write 0x%08x to unmodelled offset 0x%"
                      HWADDR_PRIx "\n", TYPE_CDNS_UFSHC, v, addr);
    }
}

static const MemoryRegionOps cdns_ufshc_ops = {
    .read = cdns_ufshc_read,
    .write = cdns_ufshc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void cdns_ufshc_reset_hold(Object *obj, ResetType type)
{
    CdnsUfshcState *s = CDNS_UFSHC(obj);

    timer_del(s->hce_timer);
    s->hce_pending = false;
    memset(s->hci, 0, sizeof(s->hci));
    memset(s->crypto, 0, sizeof(s->crypto));
    memset(s->asf, 0, sizeof(s->asf));
    memset(s->mphy, 0, sizeof(s->mphy));
    for (size_t i = 0; i < ARRAY_SIZE(ufshci_regs); i++) {
        s->hci[ufshci_regs[i].off / 4] = ufshci_regs[i].reset;
    }
    for (size_t i = 0; i < ARRAY_SIZE(asf_regs); i++) {
        s->asf[asf_regs[i].off / 4] = asf_regs[i].reset;
    }
    s->asf[A_INT_MASK / 4] = ASF_INT_BITS;
    s->asf[A_FATAL_SEL / 4] = ASF_INT_BITS;
    for (size_t i = 0; i < ARRAY_SIZE(mphy_regs); i++) {
        s->mphy[mphy_regs[i].off / 4] = mphy_regs[i].reset;
    }
    cdns_ufshc_hc_reset(s);
    cdns_ufshc_update_irq(s);
}

static void cdns_ufshc_init(Object *obj)
{
    CdnsUfshcState *s = CDNS_UFSHC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &cdns_ufshc_ops, s,
                          TYPE_CDNS_UFSHC, CDNS_UFSHC_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    qdev_init_gpio_out_named(DEVICE(obj), s->asf_irq, "asf-int", 2);
    s->hce_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cdns_ufshc_hce_done, s);
}

static void cdns_ufshc_finalize(Object *obj)
{
    timer_free(CDNS_UFSHC(obj)->hce_timer);
}

/* dme_lookup() and DME_SET index dme_key/dme_val below dme_used */
static bool cdns_ufshc_dme_used_valid(void *opaque, int version_id)
{
    CdnsUfshcState *s = opaque;

    return s->dme_used <= CDNS_UFSHC_DME_ATTRS;
}

static const VMStateDescription vmstate_cdns_ufshc = {
    .name = TYPE_CDNS_UFSHC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(hci, CdnsUfshcState, CDNS_UFSHC_HCI_WORDS),
        VMSTATE_UINT32_ARRAY(crypto, CdnsUfshcState,
                             CDNS_UFSHC_CRYPTO_WORDS),
        VMSTATE_UINT32_ARRAY(asf, CdnsUfshcState, CDNS_UFSHC_ASF_WORDS),
        VMSTATE_UINT32_ARRAY(mphy, CdnsUfshcState, CDNS_UFSHC_MPHY_WORDS),
        VMSTATE_UINT32_ARRAY(dme_key, CdnsUfshcState, CDNS_UFSHC_DME_ATTRS),
        VMSTATE_UINT32_ARRAY(dme_val, CdnsUfshcState, CDNS_UFSHC_DME_ATTRS),
        VMSTATE_UINT32(dme_used, CdnsUfshcState),
        VMSTATE_VALIDATE("dme_used <= CDNS_UFSHC_DME_ATTRS",
                         cdns_ufshc_dme_used_valid),
        VMSTATE_BOOL(hce_pending, CdnsUfshcState),
        VMSTATE_BOOL(link_up, CdnsUfshcState),
        VMSTATE_TIMER_PTR(hce_timer, CdnsUfshcState),
        VMSTATE_END_OF_LIST()
    },
};

static void cdns_ufshc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Cadence UFS host controller (UFSHCI 2.1, no device)";
    dc->vmsd = &vmstate_cdns_ufshc;
    rc->phases.hold = cdns_ufshc_reset_hold;
}

/* ---- TI J721E UFS subsystem wrapper (UFS_SYSCFG_SS_CFG) ---- */

#define SS_PID          0x00
#define SS_CTRL         0x04
#define SS_PID_VALUE    0x68556100
#define SS_CTRL_MASK    0x3f

static uint64_t ti_j721e_ufs_ss_read(void *opaque, hwaddr addr,
                                     unsigned size)
{
    TIJ721EUfsSsState *s = opaque;
    uint32_t v = 0;

    switch (addr & ~3ull) {
    case SS_PID:
        v = SS_PID_VALUE;
        break;
    case SS_CTRL:
        v = s->ctrl;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_J721E_UFS_SS, addr);
        break;
    }
    return extract32(v, (addr & 3) * 8, size * 8);
}

static void ti_j721e_ufs_ss_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIJ721EUfsSsState *s = opaque;

    if (addr == SS_CTRL && size == 4) {
        s->ctrl = val & SS_CTRL_MASK;
        qemu_set_irq(s->rst_n_pcs, s->ctrl & 1);
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte write 0x%" PRIx64 " at 0x%"
                  HWADDR_PRIx ": ignored (PID read only, CTRL 32-bit)\n",
                  TYPE_TI_J721E_UFS_SS, size, val, addr);
}

static const MemoryRegionOps ti_j721e_ufs_ss_ops = {
    .read = ti_j721e_ufs_ss_read,
    .write = ti_j721e_ufs_ss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ti_j721e_ufs_ss_reset_hold(Object *obj, ResetType type)
{
    TIJ721EUfsSsState *s = TI_J721E_UFS_SS(obj);

    s->ctrl = 0;
    qemu_set_irq(s->rst_n_pcs, 0);
}

static void ti_j721e_ufs_ss_init(Object *obj)
{
    TIJ721EUfsSsState *s = TI_J721E_UFS_SS(obj);

    memory_region_init_io(&s->iomem, obj, &ti_j721e_ufs_ss_ops, s,
                          TYPE_TI_J721E_UFS_SS, 0x100);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_out_named(DEVICE(obj), &s->rst_n_pcs, "rst-n-pcs", 1);
}

static const VMStateDescription vmstate_ti_j721e_ufs_ss = {
    .name = TYPE_TI_J721E_UFS_SS,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ctrl, TIJ721EUfsSsState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_j721e_ufs_ss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI J721E-family UFS subsystem wrapper (SS_CFG)";
    dc->vmsd = &vmstate_ti_j721e_ufs_ss;
    rc->phases.hold = ti_j721e_ufs_ss_reset_hold;
}

static const TypeInfo cdns_ufshc_types[] = {
    {
        .name = TYPE_CDNS_UFSHC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(CdnsUfshcState),
        .instance_init = cdns_ufshc_init,
        .instance_finalize = cdns_ufshc_finalize,
        .class_init = cdns_ufshc_class_init,
    }, {
        .name = TYPE_TI_J721E_UFS_SS,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ721EUfsSsState),
        .instance_init = ti_j721e_ufs_ss_init,
        .class_init = ti_j721e_ufs_ss_class_init,
    },
};

DEFINE_TYPES(cdns_ufshc_types)
