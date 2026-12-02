/*
 * Cadence MHDP8546 DisplayPort transmitter (TI J784S4 DSS_EDP0), APB side
 * and a stand-in for its internal uCPU firmware.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_DISPLAY_CDNS_MHDP8546_H
#define HW_DISPLAY_CDNS_MHDP8546_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_CDNS_MHDP8546 "cdns-mhdp8546"
OBJECT_DECLARE_SIMPLE_TYPE(CdnsMhdpState, CDNS_MHDP8546)

#define CDNS_MHDP_MMIO_SIZE     0x30a00     /* TI's dtb "mhdptx" window */
#define CDNS_MHDP_REG_WORDS     (0x10000 / 4)
#define CDNS_MHDP_RAM_SIZE      0x10000     /* IRAM, DRAM: 16384 words */
#define CDNS_MHDP_TX_DEPTH      32
#define CDNS_MHDP_RX_SIZE       1024
#define CDNS_MHDP_MSG_MAX       (4 + 256)

struct CdnsMhdpState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    QEMUTimer *tick;

    uint32_t regs[CDNS_MHDP_REG_WORDS];
    /* from the generated sheet table, filled at realize, not migrated */
    uint32_t wmask[CDNS_MHDP_REG_WORDS];
    uint32_t womask[CDNS_MHDP_REG_WORDS];
    uint32_t reset[CDNS_MHDP_REG_WORDS];
    bool known[CDNS_MHDP_REG_WORDS];
    uint8_t iram[CDNS_MHDP_RAM_SIZE];
    uint8_t dram[CDNS_MHDP_RAM_SIZE];

    /* host -> uCPU mailbox (bytes not yet taken by the firmware) */
    uint8_t tx[CDNS_MHDP_TX_DEPTH];
    uint32_t tx_count;
    /* uCPU -> host mailbox */
    uint8_t rx[CDNS_MHDP_RX_SIZE];
    uint32_t rx_head;
    uint32_t rx_count;
    /* the firmware's message being received */
    uint8_t msg[CDNS_MHDP_MSG_MAX];
    uint32_t msg_len;
    uint32_t msg_skip;

    bool imem_loaded;   /* IRAM written since the device reset */
    bool imem_new;      /* IRAM written while the uCPU did not run */
    bool fw_booted;     /* the stand-in has started */
    bool running;       /* APB_CTRL XT_RESET and XT_RUNSTALL both 0 */
    bool fw_active;     /* GENERAL_MAIN_CONTROL FW_ACTIVE */
    bool irq_level;
    /* TI wrapper DPTX_IPCFG APB_SECURE_REG_BLOCK_EN (ti-j784s4-edp) */
    bool fw_mem_block;
};

/* close (true) or open the firmware memories IRAM/DRAM to the APB */
void cdns_mhdp8546_set_fw_mem_block(CdnsMhdpState *s, bool block);

#endif
