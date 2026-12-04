/*
 * SD Association Host Standard Specification v2.0 controller emulation
 *
 * Copyright (c) 2011 Samsung Electronics Co., Ltd.
 * Mitsyanko Igor <i.mitsyanko@samsung.com>
 * Peter A.G. Crosthwaite <peter.crosthwaite@petalogix.com>
 *
 * Based on MMC controller for Samsung S5PC1xx-based board emulation
 * by Alexey Merkulov and Vladimir Monakhov.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 2 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU _General Public License along
 * with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#ifndef SDHCI_H
#define SDHCI_H

#include "hw/pci/pci_device.h"
#include "hw/core/sysbus.h"
#include "hw/sd/sd.h"
#include "qom/object.h"

/* SD/MMC host controller state */
struct SDHCIState {
    /*< private >*/
    union {
        PCIDevice pcidev;
        SysBusDevice busdev;
    };

    /*< public >*/
    SDBus sdbus;
    MemoryRegion iomem;
    AddressSpace sysbus_dma_as;
    AddressSpace *dma_as;
    MemoryRegion *dma_mr;
    const MemoryRegionOps *io_ops;

    QEMUTimer *insert_timer;       /* timer for 'changing' sd card. */
    QEMUTimer *transfer_timer;
    qemu_irq irq;

    /* Registers cleared on reset */
    uint32_t sdmasysad;    /* SDMA System Address register */
    uint16_t blksize;      /* Host DMA Buff Boundary and Transfer BlkSize Reg */
    uint16_t blkcnt;       /* Blocks count for current transfer */
    uint32_t argument;     /* Command Argument Register */
    uint16_t trnmod;       /* Transfer Mode Setting Register */
    uint16_t cmdreg;       /* Command Register */
    uint32_t rspreg[4];    /* Response Registers 0-3 */
    uint32_t prnsts;       /* Present State Register */
    uint8_t  hostctl1;     /* Host Control Register */
    uint8_t  pwrcon;       /* Power control Register */
    uint8_t  blkgap;       /* Block Gap Control Register */
    uint8_t  wakcon;       /* WakeUp Control Register */
    uint16_t clkcon;       /* Clock control Register */
    uint8_t  timeoutcon;   /* Timeout Control Register */
    uint8_t  admaerr;      /* ADMA Error Status Register */
    uint16_t norintsts;    /* Normal Interrupt Status Register */
    uint16_t errintsts;    /* Error Interrupt Status Register */
    uint16_t norintstsen;  /* normal int status enables (0x34) */
    uint16_t errintstsen;  /* error int status enables (0x36) */
    uint16_t norintsigen;  /* Normal Interrupt Signal Enable Register */
    uint16_t errintsigen;  /* error int signal enables (0x3A) */
    uint16_t acmd12errsts; /* Auto CMD12 error status register */
    uint16_t hostctl2;     /* Host Control 2 */
    uint64_t admasysaddr;  /* ADMA System Address Register */
    uint16_t vendor_spec;  /* Vendor specific register */

    /* Read-only registers */
    uint64_t capareg;      /* Capabilities Register */
    uint64_t maxcurr;      /* Maximum Current Capabilities Register */
    uint16_t version;      /* Host Controller Version Register */

    /*
     * TI K3 MMCSD (property "ti-k3", sdhci.c "TI K3 MMCSD"): the preset
     * values 0x60-0x74 and the capabilities come from the subsystem's
     * CTL_CFG registers (ti-k3-sdhci-phy), BOOT_TIMEOUT_CONTROL (0xf4) and
     * VENDOR_REGISTER (0xf8) are TI's, Block Gap Control keeps its boot
     * bits. Not cleared by a software reset.
     */
    bool ti_k3;
    uint16_t hcver;         /* property: Host Controller Version, 0: spec */
    uint16_t preset[11];    /* the halfwords at 0x60-0x74 (TI's presets) */
    uint32_t ti_vendor;     /* VENDOR_REGISTER */
    uint32_t boot_timeout;  /* BOOT_TIMEOUT_CONTROL */
    /*
     * Taps of the tuning procedure (TI: SS CTL_CFG_1 TUNINGCOUNT): Execute
     * Tuning stays set for this many tuning blocks; 0 or 1: one block.
     */
    uint8_t tuning_count;
    uint8_t tuning_left;
    uint64_t adma3_addr;    /* ADMA3 Integrated Descriptor Address (0x78) */
    bool adma3_active;      /* an ADMA3 program is running */
    bool adma3_pending;     /* the next ADMA3 program waits for its tick */
    bool adma3_last;        /* the running program's descriptor had End */
    uint16_t adma3_err0;    /* ERROR_INTR_STS when the ADMA3 started */
    bool pads_off;          /* SS PHY_CTRL_1 IOMUX_ENABLE 1: pads at GPIO */
    /*
     * "inject-error" (QOM property, uint32, also settable at run time):
     * Error Interrupt Status bits the next command meets on the bus, as
     * a card or a line fault would cause them (bits 0-3 on the CMD line,
     * 4-6 on the DAT lines, 8 the Auto CMD, with bits 17-20 choosing its
     * AUTOCMD_ERR_STS bits 1-4, a timeout when none); cleared when used.
     */
    uint32_t inject_error;
    /*
     * TI K3 "cmd-line-ns": virtual time a command spends on the CMD line,
     * Command Inhibit (CMD) 1 meanwhile; 0 (the default): a command ends
     * at its write. cmd_on_line/line_arg: the command sent and its
     * argument while cmd_timer runs.
     */
    uint32_t cmd_line_ns;
    bool cmd_on_line;
    uint32_t line_arg;
    QEMUTimer *cmd_timer;
    /*
     * TI K3 with "cmd-line-ns": the Auto CMD12 of a transfer is on the CMD
     * line for cmd_line_ns too (acmd_timer); acmd_line_err holds its fault
     * until it leaves the line; cmd_waiting: a command without data written
     * meanwhile (argument in line_arg), issued after it or, on an Auto CMD12
     * error, not issued (AUTOCMD_ERR_STS CMD_NOT_ISSUED).
     */
    bool acmd_on_line;
    bool cmd_waiting;
    uint16_t acmd_line_err;
    QEMUTimer *acmd_timer;
    bool gap_paused;        /* stopped at a block gap, can be continued */
    /*
     * TI K3: a read whose data the card does not send: Data Timeout Error
     * after TIMEOUT_CONTROL COUNTER_VALUE's interval of TMCLK
     */
    QEMUTimer *data_timeout_timer;
    uint32_t inject_now;    /* inject-error bits of the running command */

    /*
     * eMMC command queueing engine (property "cqe"; region "cqhci", the
     * CQHCI registers 0x200-0x263; sdhci-cqe.c.inc)
     */
    bool cqe;
    MemoryRegion cq_iomem;
    QEMUTimer *cq_timer;        /* the engine's next step */
    QEMUTimer *cq_ic_timer;     /* interrupt coalescing timeout */
    uint32_t cq_cap;
    uint32_t cq_cfg;
    uint32_t cq_ctl;
    uint32_t cq_is;
    uint32_t cq_iste;
    uint32_t cq_isge;
    uint32_t cq_ic;
    uint32_t cq_tdlba;
    uint32_t cq_tdlbau;
    uint32_t cq_tdbr;
    uint32_t cq_tcn;
    uint32_t cq_dqs;
    uint32_t cq_dpt;
    uint32_t cq_tclr;
    uint32_t cq_ssc1;
    uint32_t cq_ssc2;
    uint32_t cq_crdct;
    uint32_t cq_rmem;
    uint32_t cq_terri;
    uint32_t cq_cri;
    uint32_t cq_cra;
    uint32_t cq_terr_id;
    uint8_t cq_order[32];       /* outstanding tasks in submission order */
    uint8_t cq_order_n;
    uint8_t cq_ic_count;        /* interrupt coalescing counter */
    bool cq_stopped;            /* stopped by an error until halt/resume */
    bool cq_irq;                /* CQ_INTR_STS & CQ_INTR_SIG_ENA != 0 */

    uint8_t  *fifo_buffer; /* SD host i/o FIFO buffer */
    uint32_t buf_maxsz;
    uint16_t data_count;   /* current element in FIFO buffer */
    uint8_t  stopped_state;/* Current SDHC state */
    /* adma-unpaced: descriptors in a row that moved no data */
    uint32_t adma_idle_descs;
    bool     pending_insert_state;
    /* Buffer Data Port Register - virtual access point to R and W buffers */
    /* Software Reset Register - always reads as 0 */
    /* Force Event Auto CMD12 Error Interrupt Reg - write only */
    /* Force Event Error Interrupt Register- write only */
    /* RO Host Controller Version Register always reads as 0x2401 */

    /* Configurable properties */
    bool pending_insert_quirk; /* Quirk for Raspberry Pi card insert int */
    bool power_without_card; /* SD Bus Power sticks with an empty slot */
    bool bus_power_resets_card; /* SD Bus Power 1 -> 0 resets the SD card */
    bool cd_test; /* Host Control 1 bits 7:6 select Card Inserted */
    bool adma_unpaced; /* ADMA2 chains without INT run in one call */
    uint16_t requester_id_rd; /* MemTxAttrs.requester_id, 0: none */
    uint16_t requester_id_wr;
    char *dma_master;           /* "dma-master": name in error lines */
    bool data_crc_error; /* GPIO in "data-crc-error": reads fail (tuning) */
    uint32_t quirks;
    uint8_t sd_spec_version;
    uint8_t uhs_mode;
    /*
     * Write Protect pin default active low for detecting SD card
     * to be protected. Set wp_inverted to invert the signal.
     */
    bool wp_inverted;
    /* Indicate that SDMA transfer is paused due to hitting the boundary */
    bool sdma_boundary_paused;
};
typedef struct SDHCIState SDHCIState;

/*
 * Controller does not provide transfer-complete interrupt when not
 * busy.
 *
 * NOTE: This definition is taken out of Linux kernel and so the
 * original bit number is preserved
 */
#define SDHCI_QUIRK_NO_BUSY_IRQ    BIT(14)

/*
 * TI K3 MMCSD: the subsystem (ti-k3-sdhci-phy) drives the host's
 * capabilities and preset values (TRM SPRUJ52E 12.3.6, sheets 160/161
 * CTL_CFG_2-14) and reads its clock and command state.
 */
void sdhci_set_capabilities(SDHCIState *s, uint64_t caps, uint64_t maxcurr);
void sdhci_set_preset(SDHCIState *s, unsigned idx, uint16_t val);
/* SDCLK in Hz from Clock Control and the base clock; 0 while it is off */
uint64_t sdhci_sdclk_hz(SDHCIState *s);
/* no command on the CMD line (Present State Command Inhibit (CMD) clear) */
bool sdhci_cmd_idle(SDHCIState *s);
/* CQ_CAPABILITIES ITCFMUL/ITCFVAL (TI: the SS's CTL_CFG_1 CQFMUL/CQFVAL) */
void sdhci_set_cq_capabilities(SDHCIState *s, uint32_t cap);
/* the module's own reset (a SoC's module reset): the card is not reset */
void sdhci_module_reset(SDHCIState *s);
/* the pads are switched away from the controller (TI: IOMUX_ENABLE 1) */
void sdhci_set_pads_off(SDHCIState *s, bool off);

#define TYPE_PCI_SDHCI "sdhci-pci"
DECLARE_INSTANCE_CHECKER(SDHCIState, PCI_SDHCI,
                         TYPE_PCI_SDHCI)

#define TYPE_SYSBUS_SDHCI "generic-sdhci"
DECLARE_INSTANCE_CHECKER(SDHCIState, SYSBUS_SDHCI,
                         TYPE_SYSBUS_SDHCI)

#define TYPE_FSL_ESDHC_BE "fsl-esdhc-be"
#define TYPE_FSL_ESDHC_LE "fsl-esdhc-le"

#define TYPE_IMX_USDHC "imx-usdhc"

#define TYPE_S3C_SDHCI "s3c-sdhci"

#endif /* SDHCI_H */
