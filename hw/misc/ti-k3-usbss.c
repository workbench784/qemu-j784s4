/*
 * TI K3 USBSS: the wrapper, OTG, safety, RAM error injection and xHC
 * extended capability registers of a USB3 subsystem
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The J784S4's USB0: TI's USBSS_CMN wrapper at 0x04104000, its
 * RAMS_INJ_CFG block at 0x02A10000 and the Cadence USBSS-DRD controller
 * at 0x06000000 (OTG block 0h, ASF block 100h, xHC 10000h, device
 * controller 20000h). The xHC is QEMU's sysbus-xhci with TI's register
 * layout (the SoC maps it, hw/arm/ti-j784s4.c), so the host role works:
 * ports, enumeration, transfers. The device controller is not modelled.
 * Registers neither here nor in the xHCI are the register stub of
 * ti-j784s4-unmodelled.c (TI's reset values and write masks, sheet
 * 245_USB0 of TI's register workbook J784S4_Registers_Public_20250808).
 * This device serves, with the workbook's resets and access types:
 *
 * - USBSS_CMN (Reset Source sync_preset_n: the system reset and USB0's
 *   LPSC module reset, which the SoC gives this device as a cold reset):
 *   PID; USB3P0SS_W1, TI's R/W bits (19, 18:17, 16, 9, 8, 0); PWRUP_RST_N
 *   (bit 0) is the controller's power-up reset ("Set this bit after
 *   initialization steps like modestrap configuration"), taken as
 *   rst_mod_g_rst_n, the Reset Source TI gives every controller register
 *   (a reading: HW-VERIFY in ti_k3_usbss_cmn_write()): 1 -> 0 puts the
 *   OTG and ASF blocks, the xHC's Legacy Support capability and the xHC
 *   back to their reset, and OTGCMD and OTGTMR are ignored while it is 0;
 *   0 -> 1 latches OTGSTS.STRAP from MODESTRAP when MODESTRAP_SEL is 1.
 *   OVERCURRENT_SEL / OVERCURRENT_N give the controller's overcurrent
 *   input (TRM 12.2.4.3.3). STATIC_CONFIG and DEBUG_CTRL store (they
 *   drive the USB2 PHY's inputs and a debug mux, neither modelled),
 *   DEBUG_INFO and DEBUG_LINK_STATE read 0. PHY_TEST's BIST: BIST_ON
 *   with BIST_MODE_EN runs the USB2 PHY's BIST at once. DEVICE_CTRL
 *   DEV_WAKEUP drives "dev-wakeup", which the SoC ORs into irq_intr[7]
 *   ("trigger device wakeup interrupt on irq_intr[7]").
 * - OTG block (controller + 0h): CDNS_DID, CDNS_RID and OTGCAPABILITY
 *   read only; OTGCMD (10h, every bit W, reads 0): each bit is the
 *   request TI's sheet gives it: HOST_BUS_REQ sets OTGSTS.HOST_ACTIVE,
 *   DEV_BUS_REQ DEV_ACTIVE, OTG_EN/OTG_DIS set/clear OTG_IS_ENABLED,
 *   HOST_BUS_DROP / DEV_BUS_DROP clear HOST_ACTIVE / DEV_ACTIVE, and
 *   every *_SET and *_CLR pair sets/clears the OTGSTS bit of the same
 *   name. XHC_READY ("Host mode is turned on") follows HOST_BUS_REQ,
 *   DEV_READY ("Device mode is turned on") DEV_BUS_REQ; HOST_POWER_OFF /
 *   DEV_POWER_OFF ("Power Down CDNSXHCI / USBSS-DEV") clear them;
 *   HOST_POWER_OFF also resets the xHC. OTGSTS (14h), OTGSTATE (18h)
 *   read only, as above; OTGSTATE's HOST_OTG_STATE is H_HOST_MODE while
 *   the host bus is requested, DEV_OTG_STATE DEV_MODE while the device
 *   bus is, idle otherwise. OTGSTS ID_VALUE, VBUS_VALID and SESSION_VALID
 *   are the controller's iddig, vbusvalid and sessvalid: OVERRIDE's
 *   IDDIG_SEL/IDDIG_SFR and SESS_VLD_SEL/SESS_VLD_SFR when selected, else
 *   the PHY's (ID low, no VBUS: the EVM's USB0 as TI's Linux finds it in
 *   host mode). OTGIVECT (R/W1TC) latches ID_CHANGE, VBUSVALID rise/fall,
 *   OTGSESSVALID rise/fall, OVERCURRENT (the controller's overcurrent
 *   becoming active, which also clears OVERRIDE.DRIVE_VBUS_SFR) and
 *   TIMER_TMOUT (OTGTMR); OTGIRQ is high while OTGIVECT & OTGIEN is not 0.
 *   OTGTMR: TIMER_WRITE latches TIMEOUT_VALUE and TIMEOUT_UNITS (100 us,
 *   1 ms, 10 ms, 100 ms), TIMER_START starts the countdown, TIMER_STOP
 *   stops it, ITC_EN 1 keeps its timeout out of OTGIVECT. SUSP_CTRL takes
 *   writes only while PWRUP_RST_N is 0 (TI allows software to change it
 *   only while the power-on reset pwrup_rst_n is held, at configuration).
 *   CLK_FREQ, OTGSIMULATE, PHYRST_CFG, OTGCTRL1/2 and the
 *   three *_DBNC_CFG store; OTGANASTS and ADP_RAMP_TIME read 0.
 *   DB_ASF_MEM_MASK enables the ASF's report of each memory's errors.
 * - ASF block (controller + 100h): INT_RAW_STATUS latches the events,
 *   INT_STATUS those INT_MASK lets through; a W1TC write to either clears
 *   both; INT_TEST raises events; each INT_STATUS bit drives
 *   asf_int_fatal or asf_int_nonfatal by FATAL_NONFATAL_SELECT ("asf-int"
 *   1 and 0: ESM0 inputs 125 and 124). SRAM_CORR/UNCORR_FAULT_STATUS and
 *   SRAM_FAULT_STATS record the faults RAMS_INJ_CFG injects; the
 *   transaction timeout registers store (no transaction times out). The
 *   reserved words read 0.
 * - RAMS_INJ_CFG (Reset Source rst_n: the system reset and the LPSC's
 *   module reset here): PID, INFO
 *   (30 targets), SFT_RST (key 1010b resets the block), BIT1, BIT2, TRGT
 *   (a write above the target count has no effect), CTRL (ONEBIT /
 *   TWOBIT inject into the target TRGT selects, DONE, TRGT read back) and
 *   STATUS (ARMED). The injected error is seen at once and reported to
 *   the ASF as an SRAM correctable (one bit) or uncorrectable (two bits)
 *   fault of that memory (readings: HW-VERIFY in ti_k3_usbss_inject()).
 * - The xHC's Supported Protocol capabilities (USB 2.0: port 1, PSI low,
 *   full, high speed; USB 3.0: port 2, PSI SuperSpeed) and its USB Legacy
 *   Support capability: HC OS / BIOS Owned semaphores, SMI enables, SMI on
 *   OS Ownership Change set by a change of the OS semaphore, SMI on Event
 *   Interrupt / Host System Error the xHC's USBSTS EINT / HSE.
 * - The xHC's USBSTS.CNR (xHCI 5.4.2: the xHC sets it on a chip
 *   hardware reset and clears it once ready, and it then stays 0 until
 *   the next chip hardware reset): output "xhci-cnr" to the
 *   xHCI's "cnr" input, 1 from reset (system, PWRUP_RST_N, HOST_POWER_OFF)
 *   until host mode is turned on; an HCRST keeps it. USBCMD, USBSTS and
 *   all other xHC registers are QEMU's xHCI's.
 *
 * Limits (known deviations from TI's text, not readings):
 * - A controller reset leaves the controller's registers that neither
 *   this device nor the xHCI serves (the device controller's, the xHC's
 *   Cadence xECP registers at 18000h) with the register stub, keeping
 *   their values, though TI gives them the same Reset Source.
 * - The controller's registers other than OTGCMD, OTGTMR and SUSP_CTRL
 *   read and take writes whatever PWRUP_RST_N, XHC_READY or CNR (TI: the
 *   xHC's registers are "accessible through APB" once host mode is on,
 *   and software "shall not read or write" them while CNR is 1).
 * - No device role, no USB2 PHY behind the OTG block: the PHY's iddig,
 *   vbusvalid and sessvalid never change, the PHY status bits of OTGSTS
 *   (31:28, 21:20) and OTGANASTS read 0, no SRP, HNP, ADP or battery
 *   charging events (OTGCAPABILITY advertises HNP, SRP and BC); the
 *   *_DBNC_CFG debounces, CLK_FREQ and OTGSIMULATE's fast timings do not
 *   act on OTGIVECT or OTGTMR (it counts real time); OVERRIDE's UTMI
 *   signals (sleepm, suspendm, xcvrselect, termselect, opmode,
 *   txbitstuffenable, pulldowns, drive_vbus) drive nothing; the
 *   overcurrent input does not reach the xHC's PORTSC OCA/OCC.
 * - The SMI enables of USBLEGCTLSTS act on nothing (no SMI output on this
 *   SoC); SMI on BAR / PCI Command never set (no PCI configuration space).
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-usbss.h"
#include "hw/usb/xhci.h"

/* USBSS_CMN (sheet 245, USB_MMR_MMRVBP_USBSS_CMN_*) */
#define CMN_PID               0x68226900u
#define CMN_W1                0x04
#define CMN_STATIC_CONFIG     0x08
#define CMN_PHY_TEST          0x0c
#define CMN_DEBUG_CTRL        0x10
#define CMN_DEBUG_INFO        0x14
#define CMN_DEBUG_LINK_STATE  0x18
#define CMN_DEVICE_CTRL       0x1c
#define W1_RESET              0x00010000u
#define W1_RW                 0x000f0301u
#define W1_PWRUP_RST_N        (1u << 0)
#define W1_OVERCURRENT_SEL    (1u << 8)
#define W1_MODESTRAP_SEL      (1u << 9)
#define W1_OVERCURRENT_N      (1u << 16)
#define W1_MODESTRAP_SHIFT    17
#define W1_MODESTRAP_MASK     (3u << W1_MODESTRAP_SHIFT)
#define STATIC_CONFIG_RESET   0x00000080u
#define STATIC_CONFIG_RW      0x000001ffu
/*
 * PHY_TEST: BIST_MODE 17, BIST_ON 6, BIST_MODE_EN 5, BIST_MODE_SEL 4:1,
 * PLL_BYPASS_MODE 0 R/W; BIST_ERROR_COUNT 16:9, BIST_ERROR 8,
 * BIST_COMPLETE 7 R
 */
#define PHY_TEST_RW           0x0002007fu
#define PHY_TEST_BIST_ON      (1u << 6)
#define PHY_TEST_BIST_MODE_EN (1u << 5)
#define PHY_TEST_BIST_INJ     (1u << 3)     /* bist_mode_sel[2] */
#define PHY_TEST_BIST_DONE    (1u << 7)
#define PHY_TEST_BIST_ERROR   (1u << 8)
#define PHY_TEST_BIST_COUNT_SHIFT 9
#define PHY_TEST_RESULT       (0xffu << PHY_TEST_BIST_COUNT_SHIFT | \
                               PHY_TEST_BIST_ERROR | PHY_TEST_BIST_DONE)
#define DEBUG_CTRL_RW         0x0000001fu
#define DEVICE_CTRL_DEV_WAKEUP (1u << 0)

/* the controller's OTG block (sheet 245 ..._USBDRD_REGISTER_BLOCK_*) */
#define OTG_DID               0x000
#define OTG_RID               0x004
#define OTG_CAP               0x008
#define OTG_CMD               0x010
#define OTG_STS               0x014
#define OTG_STATE             0x018
#define OTG_IEN               0x020
#define OTG_IVECT             0x024
#define OTG_TMR               0x02c
#define OTG_OVERRIDE          0x044
#define OTG_SUSP_CTRL         0x048
#define OTG_ASF_MEM_MASK      0x08c
/* the ASF block (sheet 245 ..._ASF_REGISTER_BLOCK_*) */
#define ASF_INT_STATUS        0x100
#define ASF_INT_RAW           0x104
#define ASF_INT_MASK          0x108
#define ASF_INT_TEST          0x10c
#define ASF_FATAL_SEL         0x110
#define ASF_SRAM_CORR         0x120
#define ASF_SRAM_UNCORR       0x124
#define ASF_SRAM_STATS        0x128
/* ASF_TRANS_TO_ERR 4, ASF_SRAM_UNCORR_ERR 1, ASF_SRAM_CORR_ERR 0 */
#define ASF_BITS              0x13u
#define ASF_SRAM_CORR_ERR     (1u << 0)
#define ASF_SRAM_UNCORR_ERR   (1u << 1)

/* OTGCMD bits (sheet 245 ..._USBDRD_REGISTER_BLOCK_OTGCMD) */
#define OTGCMD_DEV_BUS_REQ    (1u << 0)
#define OTGCMD_HOST_BUS_REQ   (1u << 1)
#define OTGCMD_OTG_EN         (1u << 2)
#define OTGCMD_OTG_DIS        (1u << 3)
#define OTGCMD_A_DEV_EN       (1u << 4)
#define OTGCMD_A_DEV_DIS      (1u << 5)
#define OTGCMD_DEV_BUS_DROP   (1u << 8)
#define OTGCMD_HOST_BUS_DROP  (1u << 9)
#define OTGCMD_DEV_POWER_OFF  (1u << 11)
#define OTGCMD_HOST_POWER_OFF (1u << 12)
#define OTGCMD_OTG2_SWITCH    (1u << 27)
#define OTGCMD_INIT_SRP       (1u << 28)

/* OTGSTS bits (sheet 245 ..._USBDRD_REGISTER_BLOCK_OTGSTS) */
#define OTGSTS_RESET          0x00000400u
#define OTGSTS_ID_VALUE       (1u << 0)
#define OTGSTS_VBUS_VALID     (1u << 1)
#define OTGSTS_SESSION_VALID  (1u << 2)
#define OTGSTS_DEV_ACTIVE     (1u << 3)
#define OTGSTS_HOST_ACTIVE    (1u << 4)
#define OTGSTS_OTG_IS_ENABLED (1u << 5)
#define OTGSTS_OTG_MODE       (1u << 6)
#define OTGSTS_STRAP_SHIFT    12
#define OTGSTS_STRAP_MASK     (7u << OTGSTS_STRAP_SHIFT)
#define OTGSTS_XHC_READY      (1u << 26)
#define OTGSTS_DEV_READY      (1u << 27)

/* OTGSTATE (sheet 245 ..._USBDRD_REGISTER_BLOCK_OTGSTATE) */
#define OTGSTATE_RESET        0x002d0000u
#define OTGSTATE_DEV_MASK     (7u << 0)
#define OTGSTATE_DEV_MODE     (1u << 0)
#define OTGSTATE_HOST_MASK    (7u << 3)
#define OTGSTATE_H_HOST_MODE  (4u << 3)

/* OTGIVECT / OTGIEN bits (sheet 245 ..._OTGIVECT, _OTGIEN) */
#define IVECT_ID_CHANGE       (1u << 0)
#define IVECT_SESSVALID_RISE  (1u << 2)
#define IVECT_SESSVALID_FALL  (1u << 3)
#define IVECT_VBUSVALID_RISE  (1u << 4)
#define IVECT_VBUSVALID_FALL  (1u << 5)
#define IVECT_OVERCURRENT     (1u << 13)
#define IVECT_TIMER_TMOUT     (1u << 18)

/* OTGTMR (sheet 245 ..._OTGTMR, every field W) */
#define OTGTMR_VALUE_MASK     0x0000ffffu
#define OTGTMR_UNITS_SHIFT    16
#define OTGTMR_WRITE          (1u << 18)
#define OTGTMR_START          (1u << 19)
#define OTGTMR_STOP           (1u << 20)
#define OTGTMR_ITC_EN         (1u << 31)

/* OVERRIDE (sheet 245 ..._OVERRIDE) */
#define OVR_DRIVE_VBUS_SFR    (1u << 6)
#define OVR_IDDIG_SEL         (1u << 8)
#define OVR_IDDIG_SFR         (1u << 9)
#define OVR_SESS_VLD_SEL      (1u << 10)
#define OVR_SESS_VLD_SFR      (1u << 11)
#define OVR_OVERCURRENT_SEL   (1u << 12)
#define OVR_OVERCURRENT_SFR   (1u << 13)

/* RAMS_INJ_CFG (sheet 245 USB_RAMS_INJ_CFG_*) */
#define INJ_PID               0x00
#define INJ_INFO              0x04
#define INJ_SFT_RST           0x08
#define INJ_BIT1              0x10
#define INJ_BIT2              0x14
#define INJ_TRGT              0x18
#define INJ_CTRL              0x1c
#define INJ_STATUS            0x20
#define INJ_PID_VALUE         0x60000001u
#define INJ_ENDPOINTS         0x1eu
#define INJ_SFT_RST_KEY       0xau
#define INJ_CTRL_ONEBIT       (1u << 0)
#define INJ_CTRL_TWOBIT       (1u << 1)
#define INJ_CTRL_DONE         (1u << 2)
#define INJ_STATUS_ARMED      (1u << 2)

/* xHC USB Legacy Support (sheet 245 ..._XECP_USBLEGSUP, _USBLEGCTLSTS) */
#define USBLEGSUP_RESET       0x00000001u   /* CID 1, NEXTCP 0 */
#define USBLEGSUP_RW          0x01010000u   /* HCOSOS 24, HCBIOSOS 16 */
#define USBLEGSUP_HCOSOS      (1u << 24)
#define USBLEGCTLSTS_RW       0x0000e011u
#define USBLEGCTLSTS_W1C      0xe0000000u
#define USBLEGCTLSTS_SMIOSOC  (1u << 29)
#define USBLEGCTLSTS_SMIHSE   (1u << 20)
#define USBLEGCTLSTS_SMIEI    (1u << 16)
#define XHCI_USBSTS_HSE       (1u << 2)
#define XHCI_USBSTS_EINT      (1u << 3)

/*
 * The registers of the OTG and ASF blocks that store (or read only):
 * offset, TI's reset, the R/W and R/W1TC masks. The others are special
 * below; offsets in neither read 0 and take no write.
 */
static const struct {
    uint16_t off;
    uint32_t reset, rw, w1c;
} ctrl_regs[] = {
    { 0x000, 0x0004024e, 0, 0 },                    /* CDNS_DID */
    { 0x004, 0x00000200, 0, 0 },                    /* CDNS_RID */
    { 0x008, 0x1102002b, 0, 0 },                    /* OTGCAPABILITY */
    { 0x020, 0x00000000, 0xffffffff, 0 },           /* OTGIEN */
    { 0x028, 0x00200000, 0xffff0000, 0 },           /* CLK_FREQ */
    { 0x040, 0x00000000, 0x00000001, 0 },           /* OTGSIMULATE */
    { 0x04c, 0x00000e00, 0x01001f0f, 0 },           /* PHYRST_CFG */
    { 0x050, 0x00000000, 0, 0 },                    /* OTGANASTS */
    { 0x054, 0x00000000, 0, 0 },                    /* ADP_RAMP_TIME */
    { 0x058, 0x00000000, 0x001f3fff, 0 },           /* OTGCTRL1 */
    { 0x05c, 0x0420c8af, 0xffffffff, 0 },           /* OTGCTRL2 */
    { 0x060, 0x800a000a, 0x83ff03ff, 0 },           /* VBUSVALID_DBNC_CFG */
    { 0x064, 0x800a0100, 0x83ff03ff, 0 },           /* SESSVALID_DBNC_CFG */
    { 0x068, 0x800a000a, 0x83ff03ff, 0 },           /* IDDIG_DBNC_CFG */
    { 0x08c, 0xffffffff, 0xffffffff, 0 },           /* DB_ASF_MEM_MASK */
    { 0x108, 0x00000013, 0x00000013, 0 },           /* ASF_INT_MASK */
    { 0x110, 0x00000013, 0x00000013, 0 },   /* ASF_FATAL_NONFATAL_SELECT */
    { 0x120, 0x00000000, 0, 0 },            /* ASF_SRAM_CORR_FAULT_STATUS */
    { 0x124, 0x00000000, 0, 0 },          /* ASF_SRAM_UNCORR_FAULT_STATUS */
    { 0x130, 0x00000000, 0x8000ffff, 0 },           /* ASF_TRANS_TO_CTRL */
    { 0x134, 0xffffffff, 0xffffffff, 0 },   /* ASF_TRANS_TO_FAULT_MASK */
    { 0x138, 0x00000000, 0, 0x0000003f },   /* ASF_TRANS_TO_FAULT_STATUS */
};

/* SUSP_CTRL: SUSPEND_DELAY_CAPABILITY (19) R, 18:0 R/W */
#define SUSP_CTRL_RESET       0x00080310u
#define SUSP_CTRL_RW          0x0007ffffu
/* OVERRIDE's R/W bits: 27:8, 6:5, 3:0 */
#define OVERRIDE_RW           0x0fffff6fu

/*
 * The xHC's two Supported Protocol capabilities with their PSI dwords,
 * xHC + 8040h to 8073h (sheet 245 ..._XECP_SUPP_USB2_*, _XECP_PSI_*,
 * _XECP_SUPP_USB3_*, _PSI_SUPER_SPEED; all fields R): USB 2.0 at port 1
 * (one port; L1C, HLC, BLC), PSI full (PSIV 1, 12 Mb/s), low (2, 1500
 * Kb/s) and high speed (3, 480 Mb/s); USB 3.0 at port 2, PSI SuperSpeed
 * (4, 5 Gb/s, full duplex). QEMU's xHCI reports these PSIVs in PORTSC's
 * Port Speed (xHCI's default speed IDs) on the ports the SoC gives it.
 */
static const uint32_t xecp_supp[TI_K3_USBSS_XECP_SIZE / 4] = {
    0x02000802, 0x20425355, 0x30190101, 0x00000000,
    0x000c0021, 0x05dc0012, 0x01e00023, 0x00000000,   /* 805Ch: no register */
    0x03000802, 0x20425355, 0x10000102, 0x00000000,
    0x00050134,
};

static const int64_t otgtmr_unit_ns[4] = {
    100 * SCALE_US, SCALE_MS, 10 * SCALE_MS, 100 * SCALE_MS,
};

/*
 * The *_SET / *_CLR pairs of OTGCMD and the OTGSTS bit each one sets or
 * clears (TI names the target in the field's text where it gives one; the
 * others by the same field name).
 * HW-VERIFY(usb): each OTGCMD *_SET / *_CLR pair sets / clears at once the OTGSTS bit of the same name (SS_HOST_DISABLED bit 7, SS_PERIPH_DISABLED 8, DEV_VBUS_DEB_SHORT 9, DEV_SESS_VLD_USE 10, H_WRST_FOR_SWAP 15, DEV_DEVEN_FORCE 16, D_WRST_FOR_SWAP 17, A_SET_B_HNP_EN 23, B_HNP_EN 25), a SET and its CLR in one write leave the bit clear; TI: sheet 245 OTGCMD names the OTGSTS bit for DEV_VBUS_DEB_SHORT and DEV_DEVEN_FORCE only ("causes ... bit in OTGSTS set/clear"), the others by the field name; both at once not stated; check: EVM, U-Boot, USB0 out of reset and host off: mw.l 0x06000010 0x00080000 (SS_HOST_DISABLED_SET), md.l 0x06000014 1: bit 7 set; mw.l 0x06000010 0x00100000: bit 7 clear
 */
static const struct {
    uint32_t set, clr, sts;
} otgcmd_pairs[] = {
    { 1u << 6,  1u << 7,  1u << 10 },   /* DEV_SESS_VLD_USE */
    { 1u << 13, 1u << 14, 1u << 16 },   /* DEV_DEVEN_FORCE */
    { 1u << 15, 1u << 16, 1u << 15 },   /* H_WRST_FOR_SWAP */
    { 1u << 17, 1u << 18, 1u << 17 },   /* D_WRST_FOR_SWAP */
    { 1u << 19, 1u << 20, 1u << 7 },    /* SS_HOST_DISABLED */
    { 1u << 21, 1u << 22, 1u << 8 },    /* SS_PERIPH_DISABLED */
    { 1u << 23, 1u << 24, 1u << 23 },   /* A_SET_B_HNP_EN */
    { 1u << 25, 1u << 26, 1u << 25 },   /* B_HNP_EN */
    { 1u << 29, 1u << 30, 1u << 9 },    /* DEV_VBUS_DEB_SHORT */
};

static int ctrl_reg_find(hwaddr off)
{
    for (int i = 0; i < ARRAY_SIZE(ctrl_regs); i++) {
        if (ctrl_regs[i].off == off) {
            return i;
        }
    }
    return -1;
}

static inline uint32_t *ctrl_word(TIK3UsbssState *s, hwaddr off)
{
    return &s->ctrl[off / 4];
}

static void ti_k3_usbss_set_cnr(TIK3UsbssState *s, bool cnr)
{
    s->xhci_cnr = cnr;
    qemu_set_irq(s->xhci_cnr_irq, cnr);
}

static void ti_k3_usbss_update_irqs(TIK3UsbssState *s)
{
    uint32_t st = *ctrl_word(s, ASF_INT_STATUS);
    uint32_t fatal = *ctrl_word(s, ASF_FATAL_SEL);

    qemu_set_irq(s->otg_irq,
                 !!(*ctrl_word(s, OTG_IVECT) & *ctrl_word(s, OTG_IEN)));
    qemu_set_irq(s->asf_irq[0], !!(st & ~fatal & ASF_BITS));
    qemu_set_irq(s->asf_irq[1], !!(st & fatal & ASF_BITS));
    qemu_set_irq(s->wakeup_irq,
                 !!(s->device_ctrl & DEVICE_CTRL_DEV_WAKEUP));
}

/* An ASF event: the raw status, and the masked status if INT_MASK lets it */
static void ti_k3_usbss_asf_raise(TIK3UsbssState *s, uint32_t bits)
{
    bits &= ASF_BITS;
    *ctrl_word(s, ASF_INT_RAW) |= bits;
    *ctrl_word(s, ASF_INT_STATUS) |= bits & ~*ctrl_word(s, ASF_INT_MASK);
}

/*
 * The controller's iddig, vbusvalid / sessvalid and overcurrent as
 * OVERRIDE and USB3P0SS_W1 select them. The PHY gives ID low and no VBUS;
 * the port_overcurrent_n input is inactive.
 * HW-VERIFY(usb): with no PHY or board signal modelled, the controller's own inputs are ID low (OTGSTS.ID_VALUE 0, A-device), no VBUS (VBUS_VALID, SESSION_VALID 0) and port_overcurrent_n inactive (no overcurrent while USB3P0SS_W1.OVERCURRENT_SEL is 0); ID_VALUE reads the selected iddig whatever OVERRIDE.IDPULLUP; TI: sheet 245 OTGSTS ID_VALUE ("only valid when idpullup ... is set"), USB3P0SS_W1 OVERCURRENT_SEL ("0 - port_overcurrent_n input is used"), silent on the EVM's levels; check: EVM, U-Boot, USB0 out of reset with nothing on the USB0 connector: md.l 0x06000014 1: bits 2:0 = 000; mw.l 0x06000044 0x00000001 (IDPULLUP); wait 50 ms; md.l 0x06000014 1: bit 0 shows the connector's ID (0 expected with the EVM's Type-C port in host role)
 * HW-VERIFY(usb): OVERRIDE's SFR bit of each override is the bit above its SEL bit (IDDIG 9/8, SESS_VLD 11/10, OVERCURRENT 13/12, TERMSEL 15/14), SESS_VLD_SFR drives both vbusvalid and sessvalid, and the overcurrent signal is active low (OVERCURRENT_SEL 1 with OVERCURRENT_SFR 0 is an overcurrent); OVERRIDE.OVERCURRENT_SEL overrides the input USB3P0SS_W1 selects; TI: sheet 245 OVERRIDE gives bit 15 (named OVERRIDE_TERMSEL_SFR) the overcurrent text ("0: overcurrent = 0 ... active state is low") and bit 13 (named OVERCURRENT_SFR) the termselect text, the names and the descriptions swapped; SESS_VLD_SFR "Vbusvalid/Sessvalid = 1"; the order of the two overcurrent selects not stated; check: EVM, U-Boot, USB0 out of reset: mw.l 0x06000020 0x2000 (OVERCURRENT_INT_EN); mw.l 0x06000044 0x3000 (SEL 12, SFR 13: no overcurrent); md.l 0x06000024 1: bit 13 clear; mw.l 0x06000044 0x1000; md.l 0x06000024 1: bit 13 set if the model is right (set already after the first write would mean bit 15 is the SFR)
 */
static void ti_k3_usbss_otg_inputs(TIK3UsbssState *s, bool events)
{
    uint32_t ovr = *ctrl_word(s, OTG_OVERRIDE);
    uint32_t *ivect = ctrl_word(s, OTG_IVECT);
    bool id = (ovr & OVR_IDDIG_SEL) ? !!(ovr & OVR_IDDIG_SFR) : false;
    bool vld = (ovr & OVR_SESS_VLD_SEL) ? !!(ovr & OVR_SESS_VLD_SFR) : false;
    bool oc_n = (s->w1 & W1_OVERCURRENT_SEL) ? !!(s->w1 & W1_OVERCURRENT_N)
                                             : true;
    bool oc;

    if (ovr & OVR_OVERCURRENT_SEL) {
        oc_n = !!(ovr & OVR_OVERCURRENT_SFR);
    }
    oc = !oc_n;
    if (events) {
        if (id != s->in_id) {
            *ivect |= IVECT_ID_CHANGE;
        }
        if (vld != s->in_vbus) {
            *ivect |= vld ? IVECT_VBUSVALID_RISE : IVECT_VBUSVALID_FALL;
        }
        if (vld != s->in_sess) {
            *ivect |= vld ? IVECT_SESSVALID_RISE : IVECT_SESSVALID_FALL;
        }
        if (oc && !s->in_oc) {
            /* an over-current clears DRIVE_VBUS_SFR by itself */
            *ivect |= IVECT_OVERCURRENT;
            *ctrl_word(s, OTG_OVERRIDE) &= ~OVR_DRIVE_VBUS_SFR;
        }
    }
    s->in_id = id;
    s->in_vbus = vld;
    s->in_sess = vld;
    s->in_oc = oc;
}

/*
 * The xHC's chip hardware reset (the controller's reset, HOST_POWER_OFF):
 * QEMU's xHCI back to its reset, not ready (CNR 1) until host mode is
 * turned on again. reset_xhc is false inside a system reset, which
 * resets the xHC itself.
 */
static void ti_k3_usbss_xhc_reset(TIK3UsbssState *s, bool reset_xhc)
{
    if (reset_xhc && s->xhci) {
        device_cold_reset(s->xhci);
    }
    ti_k3_usbss_set_cnr(s, true);
}

/*
 * The controller's own reset (PWRUP_RST_N low, taken as rst_mod_g_rst_n):
 * the OTG and ASF blocks, the xHC's Legacy Support capability and the xHC
 * (QEMU's xHCI, all its registers and state). Limit (a known deviation,
 * not a reading): the controller's other registers under the same Reset
 * Source (the device controller's, the xHC's Cadence xECP registers at
 * 18000h) stay with the register stub and keep their values.
 */
static void ti_k3_usbss_ctrl_reset(TIK3UsbssState *s, bool reset_xhc)
{
    memset(s->ctrl, 0, sizeof(s->ctrl));
    for (int i = 0; i < ARRAY_SIZE(ctrl_regs); i++) {
        *ctrl_word(s, ctrl_regs[i].off) = ctrl_regs[i].reset;
    }
    *ctrl_word(s, OTG_SUSP_CTRL) = SUSP_CTRL_RESET;
    s->otgsts = OTGSTS_RESET;
    s->otgstate = OTGSTATE_RESET;
    s->tmr_value = 0;
    s->tmr_units = 0;
    s->tmr_itc = false;
    timer_del(s->otg_timer);
    ti_k3_usbss_otg_inputs(s, false);
    s->usblegsup = USBLEGSUP_RESET;
    s->usblegctlsts = 0;
    ti_k3_usbss_xhc_reset(s, reset_xhc);
}

/* RAMS_INJ_CFG's registers at their reset (system reset, SFT_RST) */
static void ti_k3_usbss_inj_reset(TIK3UsbssState *s)
{
    s->inj_bit1 = 0;
    s->inj_bit2 = 0;
    s->inj_trgt = 0;
    s->inj_ctrl = 0;
    s->inj_target = 0;
    s->inj_armed = false;
    s->inj_done = false;
}

/*
 * Accesses of 1, 2 or 4 bytes reach only the addressed bytes of the 32-bit
 * register (a 64-bit one is split in two by the memory core), as the
 * stub under these registers gave them.
 * HW-VERIFY(usb): a 1- or 2-byte read of these registers returns the addressed bytes of the 32-bit value and a 1- or 2-byte write changes only those bytes (into OTGCMD the other bytes act as 0, so a byte write of HOST_BUS_REQ turns host mode on), an 8-byte read returns the two registers at the address and the next, the lower address in bits 31:0 (PID and W1, OTGSTS and OTGSTATE), and OTGCMD (every field W) reads 0; TI: sheet 245 gives 32-bit registers and access types only, silent on narrower and wider accesses and on what a W field reads; check: EVM, U-Boot, USB0 powered and out of reset (0x04104004 bit 0 = 1), host off (mw.l 0x06000010 0x00001200): md.b 0x06000015 1 equals bits 15:8 of md.l 0x06000014 1; md.l 0x06000010 1: 0; md.q 0x04104000 1: 0x68226900 in bits 31:0 and W1 in 63:32; md.q 0x06000014 1: OTGSTS in 31:0, OTGSTATE in 63:32; mw.b 0x06000010 0x02, md.l 0x06000014 1: bits 26 and 4 set and bits 17 and 25 clear (a byte copied to every lane would set them) if the model is right
 */
static unsigned lane_shift(hwaddr addr)
{
    return (addr & 3) * 8;
}

static uint32_t lane_mask(hwaddr addr, unsigned size)
{
    return MAKE_64BIT_MASK(lane_shift(addr), size * 8);
}

static uint32_t lane_merge(uint32_t old, hwaddr addr, uint64_t val,
                           unsigned size)
{
    uint32_t mask = lane_mask(addr, size);

    return (old & ~mask) | (((uint32_t)val << lane_shift(addr)) & mask);
}

/* A write of the written bytes only (@v: the bits in place, @m: bytes) */
static uint32_t store_rw(uint32_t old, uint32_t v, uint32_t m, uint32_t rw)
{
    return (old & ~(rw & m)) | (v & rw & m);
}

/*
 * PHY_TEST's BIST: BIST_ON going 1 with BIST_MODE_EN runs the USB2 PHY's
 * BIST, which completes at once.
 * HW-VERIFY(usb): writing PHY_TEST BIST_ON 0 -> 1 with BIST_MODE_EN 1 completes the USB2 PHY's BIST at once: BIST_COMPLETE 1, BIST_ERROR_COUNT 0 and BIST_ERROR 0, or with error injection (BIST_MODE_SEL bit 2, PHY_TEST bit 3) BIST_ERROR 1 and BIST_ERROR_COUNT 1; the results stay until the next run or reset, BIST_ON 0 leaves them; without BIST_MODE_EN nothing runs; TI: sheet 245 PHY_TEST ("Setting this bit starts the BIST operation", BIST_COMPLETE "indicates that the BIST operation is completed", BIST_ERROR "completed with error", the count "resets when bist_on is set"), silent on the duration, on what error injection makes the PHY report and on the PHY state needed; check: EVM, U-Boot, USB0 out of reset with nothing on the port: mw.l 0x0410400c 0x00020020 (BIST_MODE, BIST_MODE_EN); mw.l 0x0410400c 0x00020060 (BIST_ON); md.l 0x0410400c 1: bit 7 set, bits 16:8 clear; mw.l 0x0410400c 0x00020028; mw.l 0x0410400c 0x00020068; md.l 0x0410400c 1: bits 8 and 7 set and the count non-zero if the model is right
 */
static void ti_k3_usbss_phy_test(TIK3UsbssState *s, uint32_t v, uint32_t m)
{
    uint32_t old = s->phy_test;
    uint32_t pt = store_rw(old, v, m, PHY_TEST_RW);

    if ((pt & PHY_TEST_BIST_ON) && !(old & PHY_TEST_BIST_ON) &&
        (pt & PHY_TEST_BIST_MODE_EN)) {
        pt &= ~PHY_TEST_RESULT;
        pt |= PHY_TEST_BIST_DONE;
        if (pt & PHY_TEST_BIST_INJ) {
            pt |= PHY_TEST_BIST_ERROR | (1u << PHY_TEST_BIST_COUNT_SHIFT);
        }
    }
    s->phy_test = pt;
}

/*
 * USBSS_CMN: PID 0h, W1 4h, STATIC_CONFIG 8h, PHY_TEST Ch, DEBUG_CTRL
 * 10h, DEBUG_INFO 14h, DEBUG_LINK_STATE 18h, DEVICE_CTRL 1Ch. A 64-bit
 * access at the region's last word reaches past it in the second half
 * (the memory core splits it here): that half reads 0 and takes no write,
 * as the stub did past a block's end.
 */
static uint64_t ti_k3_usbss_cmn_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    uint32_t v;

    switch (addr & ~3) {
    case 0x0:
        v = CMN_PID;
        break;
    case CMN_W1:
        v = s->w1;
        break;
    case CMN_STATIC_CONFIG:
        v = s->static_config;
        break;
    case CMN_PHY_TEST:
        v = s->phy_test;
        break;
    case CMN_DEBUG_CTRL:
        v = s->debug_ctrl;
        break;
    case CMN_DEVICE_CTRL:
        v = s->device_ctrl;
        break;
    default:    /* DEBUG_INFO, DEBUG_LINK_STATE: 0; past the region */
        v = 0;
        break;
    }
    return v >> lane_shift(addr);
}

static void ti_k3_usbss_w1_write(TIK3UsbssState *s, uint32_t v)
{
    uint32_t old = s->w1;

    s->w1 = (s->w1 & ~W1_RW) | (v & W1_RW);
    if ((old & W1_PWRUP_RST_N) && !(s->w1 & W1_PWRUP_RST_N)) {
        /*
         * HW-VERIFY(usb): PWRUP_RST_N is the controller's rst_mod_g_rst_n: writing it 1 -> 0 at once puts OTGSTS, OTGSTATE and the whole xHC (QEMU's xHCI: every operational, runtime and port register and its rings) back to their reset (XHC_READY 0, HOST_ACTIVE 0, H_IDLE, CNR 1); TI: sheet 245 USB3P0SS_W1 PWRUP_RST_N ("Power up reset for the Controller", its own Reset Source sync_preset_n) and the controller registers' Reset Source rst_mod_g_rst_n, no text joining the two; check: EVM, U-Boot, USB0 powered: mw.l 0x04104004 0x00010200; mw.l 0x04104004 0x00010201 (out of reset, MODESTRAP_SEL 1, MODESTRAP 00), mw.l 0x06000010 0x0000000a (host on), md.l 0x06000014 1 (bit 26 set); mw.l 0x04104004 0x00010200; mw.l 0x04104004 0x00010201; md.l 0x06000014 1: bits 26 and 4 clear if the model is right (the xHC's USBSTS is not read: with XHC_READY 0 TI's text does not make it reachable)
         */
        ti_k3_usbss_ctrl_reset(s, true);
    } else if (!(old & W1_PWRUP_RST_N) && (s->w1 & W1_PWRUP_RST_N)) {
        /*
         * HW-VERIFY(usb): with MODESTRAP_SEL 1 the controller latches OTGSTS.STRAP = MODESTRAP << 1 (01 host -> 010, 10 device -> 100) when PWRUP_RST_N goes 1, and with MODESTRAP_SEL 0 (the usb_mode_strap input) STRAP reads 000; TI: sheet 245 USB3P0SS_W1 MODESTRAP (01 starts the controller as host, 10 as device; written before PWRUP_RST_N) and OTGSTS STRAP (010 host, 100 device) give the two codes, not the mapping nor the J784S4's strap input; check: on the EVM from U-Boot (USB0 powered on, as TI's Linux leaves it) write 0x04104004 = 0x00030200, then 0x00030201, read 0x06000014: bits 14:12 = 010 if the model is right; then 0x00010000 and 0x00010001 (MODESTRAP_SEL 0): 000
         */
        uint32_t strap = 0;

        if (s->w1 & W1_MODESTRAP_SEL) {
            strap = ((s->w1 & W1_MODESTRAP_MASK) >> W1_MODESTRAP_SHIFT) << 1;
        }
        s->otgsts = deposit32(s->otgsts, OTGSTS_STRAP_SHIFT, 3, strap);
    }
    /* overcurrent (TRM 12.2.4.3.3), seen while out of reset */
    ti_k3_usbss_otg_inputs(s, s->w1 & W1_PWRUP_RST_N);
}

static void ti_k3_usbss_cmn_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    uint32_t v = lane_merge(0, addr, val, size);
    uint32_t m = lane_mask(addr, size);

    switch (addr & ~3) {
    case 0x0:
    case CMN_DEBUG_INFO:
    case CMN_DEBUG_LINK_STATE:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08" PRIx64 " to "
                      "read-only USBSS_CMN +0x%" HWADDR_PRIx " ignored\n",
                      s->path, val, addr & ~3);
        return;
    case CMN_W1:
        ti_k3_usbss_w1_write(s, lane_merge(s->w1, addr, val, size));
        break;
    case CMN_STATIC_CONFIG:
        s->static_config = store_rw(s->static_config, v, m,
                                    STATIC_CONFIG_RW);
        break;
    case CMN_PHY_TEST:
        ti_k3_usbss_phy_test(s, v, m);
        break;
    case CMN_DEBUG_CTRL:
        s->debug_ctrl = store_rw(s->debug_ctrl, v, m, DEBUG_CTRL_RW);
        break;
    case CMN_DEVICE_CTRL:
        /*
         * HW-VERIFY(usb): DEV_WAKEUP holds irq_intr[7] (USB0_IRQ_OUT_7, ORed with the xHC's interrupter 7) high while it is 1, in any mode, until software writes it 0; TI: sheet 245 USB3P0SS_DEVICE_CTRL DEV_WAKEUP ("Set this bit to trigger device wakeup interrupt on irq_intr[7]"), TRM Table 12-191 (IRQ[7] the device wakeup request in device mode, Level), silent on host mode and on whether the bit clears itself; check: EVM, U-Boot, USB0 out of reset, GIC SPI 103 (INTID 135) enabled and not otherwise pending: mw.l 0x0410401c 1; read GICD_ISPENDR4 (0x01800210) bit 7: set; md.l 0x0410401c 1: 1; mw.l 0x0410401c 0: bit 7 clear if the model is right
         */
        s->device_ctrl = store_rw(s->device_ctrl, v, m,
                                  DEVICE_CTRL_DEV_WAKEUP);
        break;
    default:
        return;     /* past the region (the second half of a 64-bit write) */
    }
    ti_k3_usbss_update_irqs(s);
}

static uint32_t ti_k3_usbss_otgsts(TIK3UsbssState *s)
{
    return s->otgsts | (s->in_id ? OTGSTS_ID_VALUE : 0) |
           (s->in_vbus ? OTGSTS_VBUS_VALID : 0) |
           (s->in_sess ? OTGSTS_SESSION_VALID : 0);
}

static uint64_t ti_k3_usbss_ctrl_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    hwaddr off = addr & ~3;
    uint32_t v;

    if (off >= TI_K3_USBSS_CTRL_SIZE) {
        return 0;   /* past the region (the second half of a 64-bit access) */
    }
    switch (off) {
    case OTG_CMD:       /* every bit W, reads 0 */
    case OTG_TMR:
    case ASF_INT_TEST:
        v = 0;
        break;
    case OTG_STS:
        v = ti_k3_usbss_otgsts(s);
        break;
    case OTG_STATE:
        v = s->otgstate;
        break;
    default:
        v = s->ctrl[off / 4];
        break;
    }
    return v >> lane_shift(addr);
}

static void ti_k3_usbss_otgcmd(TIK3UsbssState *s, uint32_t cmd)
{
    for (size_t i = 0; i < ARRAY_SIZE(otgcmd_pairs); i++) {
        if (cmd & otgcmd_pairs[i].set) {
            s->otgsts |= otgcmd_pairs[i].sts;
        }
        if (cmd & otgcmd_pairs[i].clr) {
            s->otgsts &= ~otgcmd_pairs[i].sts;
        }
    }
    if (cmd & OTGCMD_OTG_EN) {
        s->otgsts |= OTGSTS_OTG_IS_ENABLED;
    }
    if (cmd & OTGCMD_OTG_DIS) {
        s->otgsts &= ~OTGSTS_OTG_IS_ENABLED;
    }
    /*
     * HW-VERIFY(usb): A_DEV_EN clears OTGSTS.OTG_MODE (A-device) and A_DEV_DIS sets it (B-device); TI: sheet 245 OTGCMD A_DEV_EN "Configure OTG as A-Device", A_DEV_DIS "as B-Device", OTGSTS OTG_MODE "0 - A-Device 1 - B-Device", the link not stated; check: EVM, U-Boot, USB0 out of reset: mw.l 0x06000010 0x00000014 (OTG_EN | A_DEV_EN), md.l 0x06000014 1: bit 6 = 0; mw.l 0x06000010 0x00000024: bit 6 = 1
     */
    if (cmd & OTGCMD_A_DEV_EN) {
        s->otgsts &= ~OTGSTS_OTG_MODE;
    }
    if (cmd & OTGCMD_A_DEV_DIS) {
        s->otgsts |= OTGSTS_OTG_MODE;
    }
    /*
     * HW-VERIFY(usb): HOST_BUS_REQ sets OTGSTS.XHC_READY and HOST_ACTIVE and OTGSTATE.HOST_OTG_STATE = H_HOST_MODE at once, and clears the xHCI's USBSTS.CNR (the xHC is ready once host mode is on); DEV_BUS_REQ likewise sets DEV_READY, DEV_ACTIVE and DEV_OTG_STATE = DEV_MODE; HOST_BUS_DROP / DEV_BUS_DROP clear *_ACTIVE and return the state to H_IDLE / DEV_IDLE, HOST_POWER_OFF / DEV_POWER_OFF clear XHC_READY / DEV_READY (HOST_POWER_OFF also resets the whole xHC, QEMU's xHCI, CNR 1); none of them moves OTGSTATE bits 21:8 (HOST_POWER_STATE and DEV_POWER_STATE stay POWER_ISO_DIS, APB_AXI_CTRL, PIPE_CTRL and UTMI_CTRL both modes off), though TI's power FSMs and mux selectors would; TI: sheet 245 OTGCMD ("It will set HOST_ACTIVE bit", "It will clear HOST_ACTIVE bit", "Power Down CDNSXHCI"), OTGSTS XHC_READY ("Host mode is turned on"), USBSTS CNR (cleared "when the xHC is ready"); the delays, which request sets the READY bits, the FSM states and what bits 21:8 read in each mode are not given; Linux cdns_drd_host_on() polls XHC_READY for up to 100 ms after HOST_BUS_REQ | OTG_DIS; check: EVM, U-Boot, USB0 out of reset (0x04104004 bit 0 = 1), host off first (mw.l 0x06000010 0x00001200; md.l 0x06000014 1: bit 26 clear): mw.l 0x06000010 0x0000000a; md.l 0x06000014 1 (bits 26 and 4 set), md.l 0x06000018 1 (0x002d0020 if the model is right: H_HOST_MODE, bits 21:8 as at reset), md.l 0x06010084 1 (bit 11 = 0); mw.l 0x06000010 0x00001200; md.l 0x06000014 1 (bits 26 and 4 clear); md.l 0x06010084 1 (bit 11 = 1 if the model is right; a bus error or 0 there means the xHC is not reachable with host mode off and the model's CNR 1 is not observable)
     */
    if (cmd & OTGCMD_HOST_BUS_REQ) {
        s->otgsts |= OTGSTS_HOST_ACTIVE | OTGSTS_XHC_READY;
        s->otgstate = (s->otgstate & ~OTGSTATE_HOST_MASK) |
                      OTGSTATE_H_HOST_MODE;
        ti_k3_usbss_set_cnr(s, false);
    }
    if (cmd & OTGCMD_DEV_BUS_REQ) {
        s->otgsts |= OTGSTS_DEV_ACTIVE | OTGSTS_DEV_READY;
        s->otgstate = (s->otgstate & ~OTGSTATE_DEV_MASK) | OTGSTATE_DEV_MODE;
    }
    if (cmd & OTGCMD_HOST_BUS_DROP) {
        s->otgsts &= ~OTGSTS_HOST_ACTIVE;
        s->otgstate &= ~OTGSTATE_HOST_MASK;
    }
    if (cmd & OTGCMD_DEV_BUS_DROP) {
        s->otgsts &= ~OTGSTS_DEV_ACTIVE;
        s->otgstate &= ~OTGSTATE_DEV_MASK;
    }
    if (cmd & OTGCMD_HOST_POWER_OFF) {
        /*
         * HW-VERIFY(usb): OTGCMD HOST_POWER_OFF resets the whole xHC (DCBAAP, CRCR, rings, ports back to reset) and sets USBSTS.CNR until HOST_BUS_REQ; TI: sheet 245 OTGCMD HOST_POWER_OFF "Power Down CDNSXHCI" and USBSTS CNR "set by the xHC after a Chip Hardware Reset", not saying the power-down is one; check: EVM, U-Boot, USB0 out of reset and host on (mw.l 0x06000010 0xa): mw.l 0x060100b0 0x80200000; mw.l 0x06000010 0x1200; mw.l 0x06000010 0x2; md.l 0x060100b0 1: 0 if the model is right
         */
        s->otgsts &= ~OTGSTS_XHC_READY;
        ti_k3_usbss_xhc_reset(s, true);
    }
    if (cmd & OTGCMD_DEV_POWER_OFF) {
        s->otgsts &= ~OTGSTS_DEV_READY;
    }
    if (cmd & (OTGCMD_OTG2_SWITCH | OTGCMD_INIT_SRP)) {
        qemu_log_mask(LOG_UNIMP, "%s: OTGCMD 0x%08x: OTG2_SWITCH_TO_PERIPH "
                      "and INIT_SRP are not modelled (no USB bus)\n",
                      s->path, cmd);
    }
}

static void ti_k3_usbss_otg_timeout(void *opaque)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);

    if (!s->tmr_itc) {
        *ctrl_word(s, OTG_IVECT) |= IVECT_TIMER_TMOUT;
        ti_k3_usbss_update_irqs(s);
    }
}

/*
 * OTGTMR (every field W, reads 0).
 * HW-VERIFY(usb): OTGTMR counts once: TIMER_START starts TIMEOUT_VALUE x TIMEOUT_UNITS (the values the last TIMER_WRITE latched; a write with both strobes latches first) of real time, at the end OTGIVECT.TIMER_TMOUT_INT is set unless ITC_EN was 1 in the last OTGTMR write; TIMER_STOP stops it and wins over TIMER_START in one write; a TIMER_START while counting starts over; units 100 us, 1 ms, 10 ms, 100 ms whatever CLK_FREQ and OTGSIMULATE; TI: sheet 245 OTGTMR (TIMER_START "Start timer", TIMER_STOP "Stop timer", TIMER_WRITE "Timer value and units write strobe", the units, ITC_EN "The OTG_IVECT from OTGTMR is not requested"), OTGIVECT TIMER_TMOUT_INT, CLK_FREQ (the 1 ms base from stb_clk), silent on one-shot or periodic and on both strobes at once; check: EVM, U-Boot, USB0 out of reset: mw.l 0x06000024 0xffffffff; mw.l 0x0600002c 0x000d0064 (WRITE, units 1 ms, 100); mw.l 0x0600002c 0x00080000 (START); md.l 0x06000024 1 at once: bit 18 clear; after 1 s: bit 18 set; write 0x00040000 to 0x06000024, wait 1 s more: bit 18 still clear (one-shot) if the model is right
 */
static void ti_k3_usbss_otgtmr(TIK3UsbssState *s, uint32_t cmd)
{
    if (cmd & OTGTMR_WRITE) {
        s->tmr_value = cmd & OTGTMR_VALUE_MASK;
        s->tmr_units = (cmd >> OTGTMR_UNITS_SHIFT) & 3;
    }
    s->tmr_itc = !!(cmd & OTGTMR_ITC_EN);
    if (cmd & OTGTMR_STOP) {
        timer_del(s->otg_timer);
    } else if (cmd & OTGTMR_START) {
        timer_mod(s->otg_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)s->tmr_value * otgtmr_unit_ns[s->tmr_units]);
    }
}

/*
 * HW-VERIFY(usb): while PWRUP_RST_N is 0 the controller is held in reset and a write to OTGCMD or OTGTMR changes nothing (OTGSTS stays 0x400, XHC_READY 0, USBSTS.CNR 1, no timer runs), the write itself completing without a bus error; TI: sheet 245 USB3P0SS_W1 PWRUP_RST_N (the controller's power-up reset, to be set once initialization is done), silent on accesses to the controller while it is 0; check: EVM, U-Boot, USB0 powered and out of reset: mw.l 0x06000010 0x00001200 (host off), md.l 0x06000014 1 (bit 26 clear); mw.l 0x04104004 0x00010200 (in reset, MODESTRAP_SEL 1, MODESTRAP 00), mw.l 0x06000010 0x0000000a (HOST_BUS_REQ | OTG_DIS), mw.l 0x04104004 0x00010201, md.l 0x06000014 1: bits 26 and 4 clear if the model is right (a bus error or a hang on the OTGCMD write would also prove it wrong)
 */
static bool ti_k3_usbss_out_of_reset(TIK3UsbssState *s, const char *reg,
                                     uint32_t v)
{
    if (!(s->w1 & W1_PWRUP_RST_N)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: %s 0x%08x written while the "
                      "controller is in reset (USB3P0SS_W1 PWRUP_RST_N 0): "
                      "ignored\n", s->path, reg, v);
        return false;
    }
    return true;
}

static void ti_k3_usbss_ctrl_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    hwaddr off = addr & ~3;
    uint32_t v = lane_merge(0, addr, val, size);
    uint32_t m = lane_mask(addr, size);
    uint32_t *w;
    int i;

    if (off >= TI_K3_USBSS_CTRL_SIZE) {
        return;     /* past the region (the second half of a 64-bit write) */
    }
    w = ctrl_word(s, off);
    switch (off) {
    case OTG_CMD:
        if (ti_k3_usbss_out_of_reset(s, "OTGCMD", v)) {
            ti_k3_usbss_otgcmd(s, v);
        }
        break;
    case OTG_TMR:
        if (ti_k3_usbss_out_of_reset(s, "OTGTMR", v)) {
            ti_k3_usbss_otgtmr(s, v);
        }
        break;
    case OTG_IVECT:
        *w &= ~v;
        break;
    case OTG_OVERRIDE:
        *w = store_rw(*w, v, m, OVERRIDE_RW);
        ti_k3_usbss_otg_inputs(s, s->w1 & W1_PWRUP_RST_N);
        break;
    case OTG_SUSP_CTRL:
        /*
         * HW-VERIFY(usb): SUSP_CTRL takes writes only while USB3P0SS_W1.PWRUP_RST_N is 0; written while it is 1 it keeps its value (no bus error); TI: sheet 245 SUSP_CTRL (a configuration register software may change only while the power-on reset pwrup_rst_n is held), not saying whether hardware ignores a later write; check: EVM, U-Boot, USB0 out of reset: md.l 0x06000048 1 (0x00080310 if untouched); mw.l 0x06000048 0x00080311; md.l 0x06000048 1: 0x00080310 if the model is right; mw.l 0x04104004 0x00010000; mw.l 0x06000048 0x00080311; mw.l 0x04104004 0x00010001; md.l 0x06000048 1: 0x00080311
         */
        if (s->w1 & W1_PWRUP_RST_N) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: SUSP_CTRL 0x%08x written "
                          "while PWRUP_RST_N is 1: ignored\n", s->path, v);
        } else {
            *w = store_rw(*w, v, m, SUSP_CTRL_RW);
        }
        break;
    case ASF_INT_STATUS:
    case ASF_INT_RAW:
        /* a write to the raw or the masked status register clears both */
        *ctrl_word(s, ASF_INT_STATUS) &= ~(v & ASF_BITS);
        *ctrl_word(s, ASF_INT_RAW) &= ~(v & ASF_BITS);
        break;
    case ASF_INT_TEST:
        ti_k3_usbss_asf_raise(s, v);
        break;
    case ASF_SRAM_STATS:
        /*
         * HW-VERIFY(usb): any write to ASF_SRAM_FAULT_STATS clears both counts, whatever value is written; TI: sheet 245 ASF_SRAM_FAULT_STATS (a software write to any field clears the register; the fields R/W1TC); check: EVM, U-Boot, USB0 out of reset, one fault injected (mw.l 0x02a1001c 1, see RAMS_INJ_CFG): md.l 0x06000128 1: 1; mw.l 0x06000128 0; md.l 0x06000128 1: 0 if the model is right (1 would mean only written 1s clear)
         */
        *w = 0;
        break;
    default:
        i = ctrl_reg_find(off);
        if (i < 0 || !(ctrl_regs[i].rw | ctrl_regs[i].w1c)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08" PRIx64 " to "
                          "read-only or reserved controller +0x%" HWADDR_PRIx
                          " ignored\n", s->path, val, off);
            return;
        }
        *w = store_rw(*w, v, m, ctrl_regs[i].rw) & ~(v & ctrl_regs[i].w1c);
        break;
    }
    ti_k3_usbss_update_irqs(s);
}

/*
 * An error injected into memory @target: seen at once, and reported to
 * the ASF as an SRAM fault of that memory.
 * HW-VERIFY(usb): RAMS_INJ_CFG's targets are the controller's 30 memories the ASF watches (DB_ASF_MEM_MASK bit n enabling memory n's check): an injection into target n with ONEBIT is reported at once as a correctable SRAM fault (ASF_SRAM_CORR_FAULT_STATUS instance n, address 0, the correctable count of ASF_SRAM_FAULT_STATS + 1, ASF_SRAM_CORR_ERR raised), with TWOBIT (TWOBIT wins over ONEBIT) as an uncorrectable one; nothing is reported for a target whose DB_ASF_MEM_MASK bit is 0, for TRGT 30 (no such memory) or while PWRUP_RST_N is 0; TI: sheet 245 USB_RAMS_INJ_CFG (INFO ENDPOINTS 1Eh, CTRL "trigger a 1-bit / 2-bit error in target selected by TRGT"), ASF_SRAM_CORR_FAULT_STATUS ("Last SRAM instance / address that generated fault"), DB_ASF_MEM_MASK ("0-DISABLE/1-ENABLE ECC check for memories"), no text joining them, nor the time of the report (the RAM's next access), nor the address; check: EVM, U-Boot, USB0 out of reset: mw.l 0x02a10018 5 (TRGT); mw.l 0x02a1001c 1 (ONEBIT); md.l 0x06000120 1: 0x05xxxxxx; md.l 0x06000128 1: 1; md.l 0x06000104 1: bit 0 set; ESM0 raw (0x00700460) bit 28 (event 124) set after mw.l 0x06000108 0x12 (unmask SRAM_CORR, rewrite as status) if the model is right; the address bits show what the hardware gives
 */
static void ti_k3_usbss_inject(TIK3UsbssState *s, uint32_t target, bool two)
{
    uint32_t *stats = ctrl_word(s, ASF_SRAM_STATS);
    uint32_t n;

    if (!(s->w1 & W1_PWRUP_RST_N) || target >= INJ_ENDPOINTS ||
        !(*ctrl_word(s, OTG_ASF_MEM_MASK) & (1u << target))) {
        return;
    }
    if (two) {
        *ctrl_word(s, ASF_SRAM_UNCORR) = target << 24;
        n = MIN((*stats >> 16) + 1, 0xffffu);
        *stats = (*stats & 0xffffu) | (n << 16);
        ti_k3_usbss_asf_raise(s, ASF_SRAM_UNCORR_ERR);
    } else {
        *ctrl_word(s, ASF_SRAM_CORR) = target << 24;
        n = MIN((*stats & 0xffffu) + 1, 0xffffu);
        *stats = (*stats & 0xffff0000u) | n;
        ti_k3_usbss_asf_raise(s, ASF_SRAM_CORR_ERR);
    }
    ti_k3_usbss_update_irqs(s);
}

static uint64_t ti_k3_usbss_inj_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    bool sel = s->inj_target == s->inj_trgt;
    uint32_t v;

    switch (addr & ~3) {
    case INJ_PID:
        v = INJ_PID_VALUE;
        break;
    case INJ_INFO:
        v = INJ_ENDPOINTS;
        break;
    case INJ_BIT1:
        v = s->inj_bit1;
        break;
    case INJ_BIT2:
        v = s->inj_bit2;
        break;
    case INJ_TRGT:
        v = s->inj_trgt;
        break;
    case INJ_CTRL:
        v = (s->inj_trgt << 8) | (s->inj_done && sel ? INJ_CTRL_DONE : 0) |
            s->inj_ctrl;
        break;
    case INJ_STATUS:
        v = s->inj_armed && sel ? INJ_STATUS_ARMED : 0;
        break;
    default:    /* SFT_RST (W), the hole at Ch, past the region */
        v = 0;
        break;
    }
    return v >> lane_shift(addr);
}

static void ti_k3_usbss_inj_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    uint32_t v = lane_merge(0, addr, val, size);
    uint32_t m = lane_mask(addr, size);
    uint32_t old, ctrl;

    switch (addr & ~3) {
    case INJ_SFT_RST:
        if ((m & 0xf) == 0xf && (v & 0xf) == INJ_SFT_RST_KEY) {
            ti_k3_usbss_inj_reset(s);
        }
        break;
    case INJ_BIT1:
        s->inj_bit1 = store_rw(s->inj_bit1, v, m, 0xffff);
        break;
    case INJ_BIT2:
        s->inj_bit2 = store_rw(s->inj_bit2, v, m, 0xffff);
        break;
    case INJ_TRGT:
        /*
         * HW-VERIFY(usb): TRGT takes 0 to 30 (1Eh, INFO's target count) and a write of 31 leaves it unchanged; TI: sheet 245 USB_RAMS_INJ_CFG_TRGT (a value above the number of targets this configuration supports is ignored when written), INFO ENDPOINTS 1Eh, the targets' numbering not given; check: EVM, U-Boot: mw.l 0x02a10018 0x1e; md.l 0x02a10018 1: 0x1e; mw.l 0x02a10018 0x1f; md.l 0x02a10018 1: 0x1e if the model is right (0x1d after the first write would mean 30 is rejected too)
         */
        if ((m & 0xff) == 0xff && (v & 0x1f) <= INJ_ENDPOINTS) {
            s->inj_trgt = v & 0x1f;
        }
        break;
    case INJ_CTRL:
        /*
         * HW-VERIFY(usb): ONEBIT or TWOBIT written 1 (from both 0) arms the target TRGT selects and the injection completes at once: STATUS.ARMED and CTRL.DONE read 1 while TRGT still selects that target; writing both 0 ends it (ARMED and DONE 0); a write that keeps one of them 1 injects nothing new; TI: sheet 245 USB_RAMS_INJ_CFG_CTRL (1 starts an injection, 0 ends or cancels it; DONE: the target TRGT selects has finished its injection, and DONE takes precedence over ARMED), STATUS ARMED, silent on when the injection happens (the RAM's next access); check: EVM, U-Boot, USB0 out of reset: mw.l 0x02a10018 5; mw.l 0x02a1001c 1; md.l 0x02a1001c 1: 0x00000505; md.l 0x02a10020 1: 4; mw.l 0x02a10018 6; md.l 0x02a1001c 1: 0x00000601 if the model is right; mw.l 0x02a1001c 0; md.l 0x02a10020 1: 0
         */
        old = s->inj_ctrl;
        ctrl = store_rw(old, v, m, INJ_CTRL_ONEBIT | INJ_CTRL_TWOBIT);
        s->inj_ctrl = ctrl;
        if (!ctrl) {
            s->inj_armed = false;
            s->inj_done = false;
        } else if (!old) {
            s->inj_target = s->inj_trgt;
            s->inj_armed = true;
            s->inj_done = true;
            ti_k3_usbss_inject(s, s->inj_target, ctrl & INJ_CTRL_TWOBIT);
        }
        break;
    case INJ_PID:
    case INJ_INFO:
    case INJ_STATUS:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08" PRIx64 " to "
                      "read-only RAMS_INJ_CFG +0x%" HWADDR_PRIx " ignored\n",
                      s->path, val, addr & ~3);
        break;
    default:
        break;      /* the hole at Ch, past the region */
    }
}

static uint64_t ti_k3_usbss_xecp_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    hwaddr off = addr & ~3;

    if (off >= TI_K3_USBSS_XECP_SIZE) {
        return 0;
    }
    return xecp_supp[off / 4] >> lane_shift(addr);
}

static void ti_k3_usbss_xecp_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);

    if ((addr & ~3) < TI_K3_USBSS_XECP_SIZE) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%08" PRIx64 " to the "
                      "xHC's read-only Supported Protocol capability +0x%"
                      HWADDR_PRIx " ignored\n", s->path, val,
                      TI_K3_USBSS_XECP_OFF + (addr & ~3));
    }
}

static uint64_t ti_k3_usbss_leg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    uint32_t v, sts;

    switch (addr & ~3) {
    case 0x0:
        v = s->usblegsup;
        break;
    case 0x4:
        sts = s->xhci ? xhci_sysbus_usbsts(s->xhci) : 0;
        v = s->usblegctlsts |
            (sts & XHCI_USBSTS_EINT ? USBLEGCTLSTS_SMIEI : 0) |
            (sts & XHCI_USBSTS_HSE ? USBLEGCTLSTS_SMIHSE : 0);
        break;
    default:
        v = 0;
        break;
    }
    return v >> lane_shift(addr);
}

/*
 * HW-VERIFY(usb): USBLEGCTLSTS.SMIOSOC is set when a write changes USBLEGSUP's HC OS Owned Semaphore, whoever writes it, and SMIEI / SMIHSE follow USBSTS EINT / HSE at once; the SMI enables act on nothing (no SMI output on this SoC); USBLEGSUP and USBLEGCTLSTS are not reset by HCRST; TI: sheet 245 XECP_USBLEGSUP (HCOSOS, HCBIOSOS R/W), XECP_USBLEGCTLSTS (SMIOSOC goes 1 on every change of the HC OS Owned Semaphore; SMIEI / SMIHSE shadow EINT / HSE; the register sits in the aux power well), TRM Table 12-191 lists no SMI; check: EVM, U-Boot, USB0 out of reset and host on (mw.l 0x06000010 0xa): md.l 0x06018374 1: 0; mw.l 0x06018370 0x01000000; md.l 0x06018374 1: bit 29 set; mw.l 0x06018374 0x20000000: bit 29 clear if the model is right
 */
static void ti_k3_usbss_leg_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIK3UsbssState *s = TI_K3_USBSS(opaque);
    uint32_t v = lane_merge(0, addr, val, size);
    uint32_t m = lane_mask(addr, size);
    uint32_t old;

    switch (addr & ~3) {
    case 0x0:
        old = s->usblegsup;
        s->usblegsup = store_rw(old, v, m, USBLEGSUP_RW);
        if ((old ^ s->usblegsup) & USBLEGSUP_HCOSOS) {
            s->usblegctlsts |= USBLEGCTLSTS_SMIOSOC;
        }
        break;
    case 0x4:
        s->usblegctlsts = store_rw(s->usblegctlsts, v, m, USBLEGCTLSTS_RW) &
                          ~(v & USBLEGCTLSTS_W1C);
        break;
    default:
        break;
    }
}

static const MemoryRegionOps ti_k3_usbss_cmn_ops = {
    .read = ti_k3_usbss_cmn_read,
    .write = ti_k3_usbss_cmn_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps ti_k3_usbss_ctrl_ops = {
    .read = ti_k3_usbss_ctrl_read,
    .write = ti_k3_usbss_ctrl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps ti_k3_usbss_inj_ops = {
    .read = ti_k3_usbss_inj_read,
    .write = ti_k3_usbss_inj_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps ti_k3_usbss_xecp_ops = {
    .read = ti_k3_usbss_xecp_read,
    .write = ti_k3_usbss_xecp_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps ti_k3_usbss_leg_ops = {
    .read = ti_k3_usbss_leg_read,
    .write = ti_k3_usbss_leg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void ti_k3_usbss_reset_hold(Object *obj, ResetType type)
{
    TIK3UsbssState *s = TI_K3_USBSS(obj);

    s->w1 = W1_RESET;
    s->static_config = STATIC_CONFIG_RESET;
    s->phy_test = 0;
    s->debug_ctrl = 0;
    s->device_ctrl = 0;
    ti_k3_usbss_ctrl_reset(s, false);
    ti_k3_usbss_inj_reset(s);
    ti_k3_usbss_update_irqs(s);
}

static void ti_k3_usbss_init(Object *obj)
{
    TIK3UsbssState *s = TI_K3_USBSS(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->cmn_mr, obj, &ti_k3_usbss_cmn_ops, s,
                          "ti-k3-usbss.cmn", TI_K3_USBSS_CMN_SIZE);
    memory_region_init_io(&s->ctrl_mr, obj, &ti_k3_usbss_ctrl_ops, s,
                          "ti-k3-usbss.otg-asf", TI_K3_USBSS_CTRL_SIZE);
    memory_region_init_io(&s->inj_mr, obj, &ti_k3_usbss_inj_ops, s,
                          "ti-k3-usbss.rams-inj-cfg", TI_K3_USBSS_INJ_SIZE);
    memory_region_init_io(&s->xecp_mr, obj, &ti_k3_usbss_xecp_ops, s,
                          "ti-k3-usbss.xecp-supp", TI_K3_USBSS_XECP_SIZE);
    memory_region_init_io(&s->leg_mr, obj, &ti_k3_usbss_leg_ops, s,
                          "ti-k3-usbss.xecp-usbleg", TI_K3_USBSS_LEG_SIZE);
    sysbus_init_mmio(sbd, &s->cmn_mr);
    sysbus_init_mmio(sbd, &s->ctrl_mr);
    sysbus_init_mmio(sbd, &s->inj_mr);
    sysbus_init_mmio(sbd, &s->xecp_mr);
    sysbus_init_mmio(sbd, &s->leg_mr);
    s->otg_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_usbss_otg_timeout,
                                s);
    qdev_init_gpio_out_named(DEVICE(obj), &s->xhci_cnr_irq, "xhci-cnr", 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->otg_irq, "otg-irq", 1);
    qdev_init_gpio_out_named(DEVICE(obj), s->asf_irq, "asf-int", 2);
    qdev_init_gpio_out_named(DEVICE(obj), &s->wakeup_irq, "dev-wakeup", 1);
    object_property_add_link(obj, "xhci", TYPE_DEVICE,
                             (Object **)&s->xhci,
                             qdev_prop_allow_set_link_before_realize,
                             OBJ_PROP_LINK_STRONG);
}

static void ti_k3_usbss_realize(DeviceState *dev, Error **errp)
{
    TIK3UsbssState *s = TI_K3_USBSS(dev);

    s->path = object_get_canonical_path(OBJECT(dev));
}

static void ti_k3_usbss_finalize(Object *obj)
{
    TIK3UsbssState *s = TI_K3_USBSS(obj);

    timer_free(s->otg_timer);
    g_free(s->path);
}

static const VMStateDescription vmstate_ti_k3_usbss = {
    .name = TYPE_TI_K3_USBSS,
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(w1, TIK3UsbssState),
        VMSTATE_UINT32(static_config, TIK3UsbssState),
        VMSTATE_UINT32(phy_test, TIK3UsbssState),
        VMSTATE_UINT32(debug_ctrl, TIK3UsbssState),
        VMSTATE_UINT32(device_ctrl, TIK3UsbssState),
        VMSTATE_UINT32_ARRAY(ctrl, TIK3UsbssState, TI_K3_USBSS_CTRL_SIZE / 4),
        VMSTATE_UINT32(otgsts, TIK3UsbssState),
        VMSTATE_UINT32(otgstate, TIK3UsbssState),
        VMSTATE_UINT32(tmr_value, TIK3UsbssState),
        VMSTATE_UINT32(tmr_units, TIK3UsbssState),
        VMSTATE_BOOL(tmr_itc, TIK3UsbssState),
        VMSTATE_TIMER_PTR(otg_timer, TIK3UsbssState),
        VMSTATE_BOOL(in_id, TIK3UsbssState),
        VMSTATE_BOOL(in_vbus, TIK3UsbssState),
        VMSTATE_BOOL(in_sess, TIK3UsbssState),
        VMSTATE_BOOL(in_oc, TIK3UsbssState),
        VMSTATE_UINT32(inj_bit1, TIK3UsbssState),
        VMSTATE_UINT32(inj_bit2, TIK3UsbssState),
        VMSTATE_UINT32(inj_trgt, TIK3UsbssState),
        VMSTATE_UINT32(inj_ctrl, TIK3UsbssState),
        VMSTATE_UINT32(inj_target, TIK3UsbssState),
        VMSTATE_BOOL(inj_armed, TIK3UsbssState),
        VMSTATE_BOOL(inj_done, TIK3UsbssState),
        VMSTATE_UINT32(usblegsup, TIK3UsbssState),
        VMSTATE_UINT32(usblegctlsts, TIK3UsbssState),
        VMSTATE_BOOL(xhci_cnr, TIK3UsbssState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_usbss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 USBSS wrapper, OTG, ASF and RAM injection";
    dc->realize = ti_k3_usbss_realize;
    dc->vmsd = &vmstate_ti_k3_usbss;
    rc->phases.hold = ti_k3_usbss_reset_hold;
}

static const TypeInfo ti_k3_usbss_info = {
    .name = TYPE_TI_K3_USBSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3UsbssState),
    .instance_init = ti_k3_usbss_init,
    .instance_finalize = ti_k3_usbss_finalize,
    .class_init = ti_k3_usbss_class_init,
};

static void ti_k3_usbss_register_types(void)
{
    type_register_static(&ti_k3_usbss_info);
}

type_init(ti_k3_usbss_register_types)
