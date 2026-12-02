/*
 * TI K3 USBSS: the wrapper, OTG, safety (ASF), RAM error injection and xHC
 * extended capability registers of a USB3 subsystem (TI's USBSS_CMN
 * wrapper and the Cadence USBSS-DRD controller in it)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_USBSS_H
#define HW_MISC_TI_K3_USBSS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_USBSS "ti-k3-usbss"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3UsbssState, TI_K3_USBSS)

/*
 * MMIO regions, each mapped by the SoC over the register stub of its
 * block at the register's own address:
 *   0: USBSS_CMN (wrapper + 0x0): PID, USB3P0SS_W1, STATIC_CONFIG,
 *      PHY_TEST, the debug registers, DEVICE_CTRL; 32 bytes
 *   1: the controller's OTG block (controller + 0x0, CDNS_DID to
 *      DB_ASF_MEM_MASK) and its ASF block (+ 0x100 to 0x147)
 *   2: RAMS_INJ_CFG (its own block, + 0x0 to 0x23)
 *   3: the xHC's two Supported Protocol capabilities with their PSI dwords
 *      (xHC + 0x8040 to 0x8073), mapped into the xHC's window
 *   4: the xHC's USB Legacy Support capability, USBLEGSUP and
 *      USBLEGCTLSTS (xHC + 0x8370), mapped into the xHC's window
 * The xHC itself (controller + 0x10000) is QEMU's sysbus-xhci, linked as
 * property "xhci": a controller reset or HOST_POWER_OFF resets it, and
 * GPIO output "xhci-cnr" (to its "cnr" input) holds its USBSTS.CNR at 1
 * until host mode is turned on.
 * Other GPIO outputs: "otg-irq" (OTGIRQ), "asf-int" 0 and 1 (ASF_INT_NONFATAL
 * and ASF_INT_FATAL), "dev-wakeup" (DEVICE_CTRL DEV_WAKEUP, the SoC ORs
 * it into irq_intr[7]).
 */
#define TI_K3_USBSS_CMN_SIZE     0x20
#define TI_K3_USBSS_CTRL_SIZE    0x148
#define TI_K3_USBSS_INJ_SIZE     0x24
#define TI_K3_USBSS_XECP_OFF     0x8040
#define TI_K3_USBSS_XECP_SIZE    0x34
#define TI_K3_USBSS_LEG_OFF      0x8370
#define TI_K3_USBSS_LEG_SIZE     0x8

struct TIK3UsbssState {
    SysBusDevice parent_obj;
    MemoryRegion cmn_mr;
    MemoryRegion ctrl_mr;
    MemoryRegion inj_mr;
    MemoryRegion xecp_mr;
    MemoryRegion leg_mr;
    /* OTGTMR's countdown */
    QEMUTimer *otg_timer;
    /* QOM path, set at realize: names the instance in logs */
    char *path;

    /* USBSS_CMN */
    uint32_t w1;
    uint32_t static_config;
    uint32_t phy_test;
    uint32_t debug_ctrl;
    uint32_t device_ctrl;
    /* the controller's OTG and ASF blocks by word (offset / 4) */
    uint32_t ctrl[TI_K3_USBSS_CTRL_SIZE / 4];
    uint32_t otgsts;
    uint32_t otgstate;
    /* OTGTMR: value and units latched by TIMER_WRITE, ITC_EN */
    uint32_t tmr_value;
    uint32_t tmr_units;
    bool tmr_itc;
    /* the OTG inputs as last seen (iddig, vbusvalid, sessvalid, overcurrent) */
    bool in_id;
    bool in_vbus;
    bool in_sess;
    bool in_oc;
    /* RAMS_INJ_CFG */
    uint32_t inj_bit1;
    uint32_t inj_bit2;
    uint32_t inj_trgt;
    uint32_t inj_ctrl;
    uint32_t inj_target;    /* the target the injection was armed for */
    bool inj_armed;
    bool inj_done;
    /* xHC USB Legacy Support */
    uint32_t usblegsup;
    uint32_t usblegctlsts;

    /* xHC not ready (USBSTS.CNR), driven to the xHC's "cnr" input */
    bool xhci_cnr;
    qemu_irq xhci_cnr_irq;
    qemu_irq otg_irq;
    qemu_irq asf_irq[2];
    qemu_irq wakeup_irq;
    /* the xHC (sysbus-xhci), reset with the controller; may be NULL */
    DeviceState *xhci;
};

#endif
