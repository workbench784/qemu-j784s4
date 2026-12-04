/*
 * SD Association Host Standard Specification v2.0 controller emulation
 *
 * Datasheet: PartA2_SD_Host_Controller_Simplified_Specification_Ver2.00.pdf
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "system/dma.h"
#include "qemu/timer.h"
#include "qemu/bitops.h"
#include "hw/sd/sdhci.h"
#include "migration/vmstate.h"
#include "sdhci-internal.h"
#include "qemu/log.h"
#include "trace.h"
#include "qom/object.h"

#define TYPE_SDHCI_BUS "sdhci-bus"
/* This is reusing the SDBus typedef from SD_BUS */
DECLARE_INSTANCE_CHECKER(SDBus, SDHCI_BUS,
                         TYPE_SDHCI_BUS)

#define MASKED_WRITE(reg, mask, val)  (reg = (reg & (mask)) | (val))

/* TI K3 MMCSD registers (see "TI K3 MMCSD" below) */
#define TI_K3_PRESET_BASE       0x60
#define TI_K3_PRESET_LAST       0x74
#define TI_K3_PRESET_MASK       0xc7ff   /* 15:14, 10, 9:0 */
#define TI_K3_BOOT_TIMEOUT      0xf4
#define TI_K3_VENDOR            0xf8
#define TI_K3_VENDOR_RESET      0x4e20
#define TI_K3_VENDOR_MASK       0x1ffff
#define TI_K3_VENDOR_EMMC_HW_RESET (1u << 1)
#define TI_K3_BLKGAP_RESET      0x80     /* BOOT_ACK_ENA */
#define TI_K3_BLKGAP_STORED     0xfd     /* all but CONTINUE */
#define TI_K3_TRNMOD_MASK       0x01ff   /* 4.10: response check bits 8:6 */
#define TI_K3_TRNS_RESP_R5      0x0040   /* RESP_TYPE: 0 R1, 1 R5 */
#define TI_K3_TRNS_RESP_CHK     0x0080   /* RESP_ERR_CHK_ENA */
#define TI_K3_TRNS_RESP_INT_DIS 0x0100   /* RESP_INTR_DIS */
#define TI_K3_CMD_CRC_CHK       0x0008   /* COMMAND CMD_CRC_CHK_ENA */
#define TI_K3_CMD_IDX_CHK       0x0010   /* COMMAND CMD_INDEX_CHK_ENA */
#define TI_K3_R1_CHECKED        0xe6b80000u /* 31:29, 26:25, 23, 21:19 */
#define TI_K3_R5_CHECKED        0x0000008bu /* 7, 3, 1, 0 */
#define SDHC_EIS_RESP           0x0800   /* Response Error */
#define TI_K3_ACMDERR_MASK      0x00bf   /* AUTOCMD_ERR_STS bits 7, 5:0 */
#define TI_K3_ACMD12_NOT_EXEC   0x0001   /* AUTOCMD_ERR_STS ACMD12_NOT_EXEC */
#define TI_K3_ACMD_CMD_NOT_ISS  0x0080   /* AUTOCMD_ERR_STS CMD_NOT_ISSUED */
#define TI_K3_PRNSTS_NOT_ISS    (1u << 27) /* PRESENTSTATE CMD_NOT_ISS_BY_ERR */
#define TI_K3_ADMA3_ADDR        0x78     /* ADMA3 Integrated Descriptor */
#define TI_K3_TUNING_MAX_CMDS   40       /* TRM 12.3.6.4.2.3.3 */
#define SDHC_NIS_CQE            0x4000   /* command queueing interrupt */
#define SDHC_EIS_CMDCRC         0x0002
#define SDHC_EIS_CMDENDBIT      0x0004
#define SDHC_EIS_DATATIMEOUT    0x0010
#define SDHC_EIS_DATAENDBIT     0x0040
#define SDHC_EIS_TUNING         0x0400
#define SDHC_EIS_RESP           0x0800   /* Response Error (4.00) */
#define SDHC_EIS_CMD_LINE       0x000f
#define SDHC_EIS_DAT_LINE       0x0070

static inline unsigned int sdhci_get_fifolen(SDHCIState *s)
{
    return 1 << (9 + FIELD_EX32(s->capareg, SDHC_CAPAB, MAXBLOCKLENGTH));
}

/* return true on error */
static bool sdhci_check_capab_freq_range(SDHCIState *s, const char *desc,
                                         uint8_t freq, Error **errp)
{
    if (s->sd_spec_version >= 3) {
        return false;
    }
    switch (freq) {
    case 0:
    case 10 ... 63:
        break;
    default:
        error_setg(errp, "SD %s clock frequency can have value"
                   "in range 0-63 only", desc);
        return true;
    }
    return false;
}

static void sdhci_check_capareg(SDHCIState *s, Error **errp)
{
    uint64_t msk = s->capareg;
    uint32_t val;
    bool y;

    switch (s->sd_spec_version) {
    case 4:
        val = FIELD_EX64(s->capareg, SDHC_CAPAB, BUS64BIT_V4);
        trace_sdhci_capareg("64-bit system bus (v4)", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, BUS64BIT_V4, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, UHS_II);
        trace_sdhci_capareg("UHS-II", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, UHS_II, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, ADMA3);
        trace_sdhci_capareg("ADMA3", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, ADMA3, 0);

    /* fallthrough */
    case 3:
        val = FIELD_EX64(s->capareg, SDHC_CAPAB, ASYNC_INT);
        trace_sdhci_capareg("async interrupt", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, ASYNC_INT, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, SLOT_TYPE);
        if (val) {
            error_setg(errp, "slot-type not supported");
            return;
        }
        trace_sdhci_capareg("slot type", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, SLOT_TYPE, 0);

        if (val != 2) {
            val = FIELD_EX64(s->capareg, SDHC_CAPAB, EMBEDDED_8BIT);
            trace_sdhci_capareg("8-bit bus", val);
        }
        msk = FIELD_DP64(msk, SDHC_CAPAB, EMBEDDED_8BIT, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, BUS_SPEED);
        trace_sdhci_capareg("bus speed mask", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, BUS_SPEED, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, DRIVER_STRENGTH);
        trace_sdhci_capareg("driver strength mask", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, DRIVER_STRENGTH, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, TIMER_RETUNING);
        trace_sdhci_capareg("timer re-tuning", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, TIMER_RETUNING, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, SDR50_TUNING);
        trace_sdhci_capareg("use SDR50 tuning", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, SDR50_TUNING, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, RETUNING_MODE);
        trace_sdhci_capareg("re-tuning mode", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, RETUNING_MODE, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, CLOCK_MULT);
        trace_sdhci_capareg("clock multiplier", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, CLOCK_MULT, 0);

    /* fallthrough */
    case 2: /* default version */
        val = FIELD_EX64(s->capareg, SDHC_CAPAB, ADMA2);
        trace_sdhci_capareg("ADMA2", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, ADMA2, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, ADMA1);
        trace_sdhci_capareg("ADMA1", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, ADMA1, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, BUS64BIT);
        trace_sdhci_capareg("64-bit system bus (v3)", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, BUS64BIT, 0);

    /* fallthrough */
    case 1:
        y = FIELD_EX64(s->capareg, SDHC_CAPAB, TOUNIT);
        msk = FIELD_DP64(msk, SDHC_CAPAB, TOUNIT, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, TOCLKFREQ);
        trace_sdhci_capareg(y ? "timeout (MHz)" : "Timeout (KHz)", val);
        if (sdhci_check_capab_freq_range(s, "timeout", val, errp)) {
            return;
        }
        msk = FIELD_DP64(msk, SDHC_CAPAB, TOCLKFREQ, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, BASECLKFREQ);
        trace_sdhci_capareg(y ? "base (MHz)" : "Base (KHz)", val);
        if (sdhci_check_capab_freq_range(s, "base", val, errp)) {
            return;
        }
        msk = FIELD_DP64(msk, SDHC_CAPAB, BASECLKFREQ, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, MAXBLOCKLENGTH);
        if (val >= 3) {
            error_setg(errp, "block size can be 512, 1024 or 2048 only");
            return;
        }
        trace_sdhci_capareg("max block length", sdhci_get_fifolen(s));
        msk = FIELD_DP64(msk, SDHC_CAPAB, MAXBLOCKLENGTH, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, HIGHSPEED);
        trace_sdhci_capareg("high speed", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, HIGHSPEED, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, SDMA);
        trace_sdhci_capareg("SDMA", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, SDMA, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, SUSPRESUME);
        trace_sdhci_capareg("suspend/resume", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, SUSPRESUME, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, V33);
        trace_sdhci_capareg("3.3v", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, V33, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, V30);
        trace_sdhci_capareg("3.0v", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, V30, 0);

        val = FIELD_EX64(s->capareg, SDHC_CAPAB, V18);
        trace_sdhci_capareg("1.8v", val);
        msk = FIELD_DP64(msk, SDHC_CAPAB, V18, 0);
        break;

    default:
        error_setg(errp, "Unsupported spec version: %u", s->sd_spec_version);
    }
    if (msk) {
        qemu_log_mask(LOG_UNIMP,
                      "SDHCI: unknown CAPAB mask: 0x%016" PRIx64 "\n", msk);
    }
}

static uint8_t sdhci_slotint(SDHCIState *s)
{
    return (s->norintsts & s->norintsigen) || (s->errintsts & s->errintsigen) ||
         ((s->norintsts & SDHC_NIS_INSERT) && (s->wakcon & SDHC_WKUP_ON_INS)) ||
         ((s->norintsts & SDHC_NIS_REMOVE) && (s->wakcon & SDHC_WKUP_ON_RMV));
}

/* Return true if IRQ was pending and delivered */
static bool sdhci_update_irq(SDHCIState *s)
{
    bool pending;

    /*
     * The command queueing engine's interrupt is Normal Interrupt Status
     * bit 14 (Linux SDHCI_INT_CQE), a level: CQ_INTR_STS & CQ_INTR_SIG_ENA.
     * HW-VERIFY(mmc): MMCSD0's Normal Interrupt Status bit 14 (0x04F80030)
     * reads 1 while a CQ_INTR_STS bit with its CQ_INTR_SIG_ENA bit is set
     * and falls by itself when CQ_INTR_STS is cleared (a W1C of bit 14
     * alone does not clear it); TI: sheet 160 names bit 14 BOOT_COMPLETE
     * (R/W1TC) and is silent on where the CQ interrupt shows; Linux
     * sdhci.h SDHCI_INT_CQE 0x4000, sdhci_cqe_irq() clears it before
     * cqhci_irq() clears CQIS; check: Linux on the EVM with a CQ eMMC:
     * in sdhci_am654_cqhci_irq() print SDHCI_INT_STATUS before and after
     * the write of SDHCI_INT_STATUS and after cqhci_irq(): bit 14 set,
     * set, clear if the model is right
     */
    if (s->cqe) {
        if (s->cq_irq && (s->norintstsen & SDHC_NIS_CQE)) {
            s->norintsts |= SDHC_NIS_CQE;
        } else {
            s->norintsts &= ~SDHC_NIS_CQE;
        }
    }
    pending = sdhci_slotint(s);

    qemu_set_irq(s->irq, pending);

    return pending;
}

static uint8_t sdhci_get_dma_type(SDHCIState *s)
{
    uint8_t type = SDHC_DMA_TYPE(s->hostctl1);

    /*
     * In version 4 mode, the legacy ADMA2_32 encoding selects ADMA2,
     * while ADDRESSING_64 determines its address width.
     */
    if (type == SDHC_CTRL_ADMA2_32 &&
        FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, VERSION4) &&
        FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, ADDRESSING_64)) {
        return SDHC_CTRL_ADMA2_64;
    }
    /*
     * TI K3 (sheets 159/160 HOST_CONTROL1 DMA_SELECT, Version 4.00 or
     * later): 11b is "ADMA2 or ADMA3"; 64-bit Addressing in Host Control 2
     * alone selects the address width
     */
    if (s->ti_k3 && type == SDHC_CTRL_ADMA2_64 &&
        FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, VERSION4) &&
        !FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, ADDRESSING_64)) {
        return SDHC_CTRL_ADMA2_32;
    }

    return type;
}

static void sdhci_raise_insertion_irq(void *opaque)
{
    SDHCIState *s = (SDHCIState *)opaque;

    if (s->norintsts & SDHC_NIS_REMOVE) {
        timer_mod(s->insert_timer,
                qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SDHC_INSERTION_DELAY);
    } else {
        s->prnsts = 0x1ff0000;
        if (s->norintstsen & SDHC_NISEN_INSERT) {
            s->norintsts |= SDHC_NIS_INSERT;
        }
        sdhci_update_irq(s);
    }
}

/*
 * With "cd-test": Host Control 1 bit 7 (Card Detect Signal Selection)
 * set makes bit 6 (Card Detect Test Level) the card detect source, so
 * Present State Card Inserted follows it with the insertion and removal
 * interrupts; Card Detect Pin Level (bit 18) still shows the slot (SD Host
 * Controller spec 3.00 §2.2.9, §2.2.11; TI J784S4 register workbook sheets
 * 159/160 MMC_CTLCFG_HOST_CONTROL1, PRESENTSTATE).
 */
static bool sdhci_cd_test_selected(SDHCIState *s)
{
    return s->cd_test && (s->hostctl1 & SDHC_CTRL_CDTEST_EN);
}

static void sdhci_update_cd_test(SDHCIState *s)
{
    bool in = sdhci_cd_test_selected(s) ?
              (s->hostctl1 & SDHC_CTRL_CDTEST_INS) :
              (s->prnsts & SDHC_CARD_DETECT);

    if (!s->cd_test || in == !!(s->prnsts & SDHC_CARD_PRESENT)) {
        return;
    }
    if (in) {
        s->prnsts |= SDHC_CARD_PRESENT;
        if (s->norintstsen & SDHC_NISEN_INSERT) {
            s->norintsts |= SDHC_NIS_INSERT;
        }
    } else {
        s->prnsts &= ~SDHC_CARD_PRESENT;
        s->pwrcon &= ~SDHC_POWER_ON;
        s->clkcon &= ~SDHC_CLOCK_SDCLK_EN;
        if (s->norintstsen & SDHC_NISEN_REMOVE) {
            s->norintsts |= SDHC_NIS_REMOVE;
        }
    }
    sdhci_update_irq(s);
}

static void sdhci_set_inserted(DeviceState *dev, bool level)
{
    SDHCIState *s = (SDHCIState *)dev;

    trace_sdhci_set_inserted(level ? "insert" : "eject");
    if (sdhci_cd_test_selected(s)) {
        /* the pin level only: Card Inserted follows the test level */
        if (level) {
            s->prnsts |= SDHC_CARD_DETECT;
        } else {
            s->prnsts &= ~SDHC_CARD_DETECT;
        }
        return;
    }
    if ((s->norintsts & SDHC_NIS_REMOVE) && level) {
        /* Give target some time to notice card ejection */
        timer_mod(s->insert_timer,
                qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SDHC_INSERTION_DELAY);
    } else {
        if (level) {
            s->prnsts = 0x1ff0000;
            if (s->norintstsen & SDHC_NISEN_INSERT) {
                s->norintsts |= SDHC_NIS_INSERT;
            }
        } else {
            s->prnsts = 0x1fa0000;
            s->pwrcon &= ~SDHC_POWER_ON;
            s->clkcon &= ~SDHC_CLOCK_SDCLK_EN;
            if (s->norintstsen & SDHC_NISEN_REMOVE) {
                s->norintsts |= SDHC_NIS_REMOVE;
            }
        }
        sdhci_update_irq(s);
    }
}

/*
 * SD Bus Power went from 1 to 0 by a Power Control write: the card loses
 * its supply, so on the next power-up it starts from its power-on state
 * (idle, RCA 0: SD Physical Layer spec 6.4.1 power up; TI TRM SPRUJ52E
 * 12.3.6.4.1.10: a non-recoverable error is recovered by cutting the SD
 * bus power and powering it again, then initialising host and card).
 * Only with "bus-power-resets-card". An eMMC is left alone: QEMU's reset
 * of it rebuilds its EXT_CSD, whose non-volatile fields (PARTITION_CONFIG,
 * RST_n_FUNCTION, ...) a real device keeps across a power cycle.
 * The host's own resets (Software Reset For All, a module reset) are not
 * a Power Control write and reset no card: drivers redo SD Bus Power
 * after them, and a runtime-PM resume of TI's Linux driver must find its
 * card still in transfer state.
 */
static void sdhci_bus_power_off(SDHCIState *s)
{
    BusChild *kid = QTAILQ_FIRST(&s->sdbus.qbus.children);

    if (!s->bus_power_resets_card || !kid ||
            object_dynamic_cast(OBJECT(kid->child), TYPE_EMMC)) {
        return;
    }
    trace_sdhci_bus_power_off_card_reset();
    device_cold_reset(kid->child);
}

static void sdhci_set_readonly(DeviceState *dev, bool level)
{
    SDHCIState *s = (SDHCIState *)dev;

    if (s->wp_inverted) {
        level = !level;
    }

    if (level) {
        s->prnsts &= ~SDHC_WRITE_PROTECT;
    } else {
        /* Write enabled */
        s->prnsts |= SDHC_WRITE_PROTECT;
    }
}

static void sdhci_cq_reset(SDHCIState *s);

static void sdhci_reset(SDHCIState *s)
{
    DeviceState *dev = DEVICE(s);

    timer_del(s->insert_timer);
    timer_del(s->transfer_timer);
    timer_del(s->data_timeout_timer);
    timer_del(s->cmd_timer);
    s->cmd_on_line = false;
    timer_del(s->acmd_timer);
    s->acmd_on_line = false;
    s->cmd_waiting = false;
    s->acmd_line_err = 0;
    s->adma_idle_descs = 0;

    /*
     * Set all registers to 0. Capabilities/Version registers are not cleared
     * and assumed to always preserve their value, given to them during
     * initialization
     */
    memset(&s->sdmasysad, 0, (uintptr_t)&s->capareg - (uintptr_t)&s->sdmasysad);

    /* Reset other state based on current card insertion/readonly status */
    sdhci_set_inserted(dev, sdbus_get_inserted(&s->sdbus));
    sdhci_set_readonly(dev, sdbus_get_readonly(&s->sdbus));

    s->data_count = 0;
    s->stopped_state = sdhc_not_stopped;
    s->pending_insert_state = false;
    s->sdma_boundary_paused = false;
    s->gap_paused = false;
    s->adma3_active = false;
    s->adma3_addr = 0;
    s->inject_now = 0;
    if (s->ti_k3) {
        s->blkgap = TI_K3_BLKGAP_RESET;
    }
    if (s->cqe) {
        sdhci_cq_reset(s);
    }
    if (object_dynamic_cast(OBJECT(s), TYPE_FSL_ESDHC_BE) ||
            object_dynamic_cast(OBJECT(s), TYPE_FSL_ESDHC_LE)) {
        s->norintstsen = 0x013f;
        s->errintstsen = 0x117f;
    }
}

static void sdhci_poweron_reset(DeviceState *dev)
{
    /*
     * QOM (ie power-on) reset. This is identical to reset
     * commanded via device register apart from handling of the
     * 'pending insert on powerup' quirk.
     */
    SDHCIState *s = (SDHCIState *)dev;

    sdhci_reset(s);
    s->ti_vendor = s->ti_k3 ? TI_K3_VENDOR_RESET : 0;
    s->boot_timeout = 0;

    if (s->pending_insert_quirk) {
        s->pending_insert_state = true;
    }
}

void sdhci_module_reset(SDHCIState *s)
{
    sdhci_poweron_reset(DEVICE(s));
    sdhci_update_irq(s);
}

static void sdhci_data_transfer(void *opaque);
static void sdhci_adma3_next(SDHCIState *s);
static void sdhci_adma3_program(SDHCIState *s);
static void sdhci_send_command(SDHCIState *s);

#define BLOCK_SIZE_MASK (4 * KiB - 1)

/*
 * Auto CMD23 (SDHCI 3.00, Transfer Mode bits 3:2 = 10b): before a
 * multi-block data command the host sends SET_BLOCK_COUNT with Argument 2
 * (offset 0x00) on its own. Linux uses it whenever the host is 3.00 or
 * newer and does ADMA or PIO (sdhci_setup_host()), and then sends no CMD23
 * and no CMD12 itself: without it an eMMC stays in its open-ended
 * receiving-data or sending-data state after each transfer. Transfer
 * Mode keeps bit 3 for spec 3.00 hosts (SDHC_TRNMOD_V3_MASK) for this.
 */
/*
 * A command on the bus. With the pads switched away from the controller
 * (TI K3: the SS's PHY_CTRL_1 IOMUX_ENABLE 1, pads at GPIO; or MMCSD0's
 * PHY_CTRL_6 BISTENABLE 1, the PHY's BIST driving the data path) the card
 * never sees it and nothing answers.
 * The TI subsystem model does so (IOMUX_ENABLE with its "iomux-gating"
 * property, on by default; ti-k3-sdhci-phy.c has the HW-VERIFY marks).
 */
static size_t sdhci_bus_command(SDHCIState *s, SDRequest *req,
                                uint8_t *resp, size_t respsz)
{
    if (s->pads_off) {
        trace_sdhci_error("pads off the host (IOMUX_ENABLE or BIST): "
                          "no card on the bus");
        return 0;
    }
    return sdbus_do_command(&s->sdbus, req, resp, respsz);
}

void sdhci_set_pads_off(SDHCIState *s, bool off)
{
    s->pads_off = off;
}

static void sdhci_set_error(SDHCIState *s, uint16_t bits)
{
    bits &= s->errintstsen;
    if (bits) {
        s->errintsts |= bits;
        s->norintsts |= SDHC_NIS_ERR;
    }
}

/*
 * "inject-error" bit 8 (Auto CMD Error): which fault the Auto CMD meets on
 * the bus. Bits 17-20 give AUTOCMD_ERR_STS bits 1-4 (timeout, CRC, end bit,
 * index; TRM 12.3.6.4.1.10.2, sheets 159/160 AUTOCMD_ERR_STS); none of them
 * set means a timeout, no response.
 */
static uint16_t sdhci_inject_acmd_bits(SDHCIState *s)
{
    uint16_t bits = (s->inject_now >> 16) & 0x1e;

    return bits ? bits : R_SDHC_ACMD12ERRSTS_TIMEOUT_ERR_MASK;
}

static void sdhci_send_auto_cmd23(SDHCIState *s)
{
    SDRequest request;
    uint8_t response[16];
    size_t rlen;

    request.cmd = 23;
    request.arg = s->sdmasysad;
    trace_sdhci_auto_cmd23(request.arg);
    rlen = sdhci_bus_command(s, &request, response, sizeof(response));
    if (rlen != 4) {
        trace_sdhci_error("timeout waiting for Auto CMD23 response");
        s->acmd12errsts |= R_SDHC_ACMD12ERRSTS_TIMEOUT_ERR_MASK;
        if (s->errintstsen & SDHC_EISEN_CMD12ERR) {
            s->errintsts |= SDHC_EIS_CMD12ERR;
            s->norintsts |= SDHC_NIS_ERR;
        }
    }
}

/*
 * The "data-crc-error" input is high (a TI K3 PHY at a failing receive tap
 * while tuning): the card's data is read and dropped, and the transfer
 * ends with a Data CRC Error instead of data, as a wrong sample point does.
 */
/*
 * TI K3: a data error ends a multiple-block transfer before its Auto
 * CMD12 could go out: AUTOCMD_ERR_STS ACMD12_NOT_EXEC with Auto CMD Error
 * (sheets 159/160 AUTOCMD_ERR_STS[0], ERROR_INTR_STS[8] "any of D00 to
 * D05 ... changed from 0 to 1"; TRM 12.3.6.4.1.10.2 step 1)
 */
static void sdhci_acmd12_not_exec(SDHCIState *s)
{
    if (s->ti_k3 && (s->trnmod & SDHC_TRNS_MULTI) &&
        (s->trnmod & SDHC_TRNS_ACMD12)) {
        s->acmd12errsts |= TI_K3_ACMD12_NOT_EXEC;
        sdhci_set_error(s, SDHC_EIS_CMD12ERR);
    }
}

static void sdhci_fail_read(SDHCIState *s, uint16_t err)
{
    const uint16_t blk_size = s->blksize & BLOCK_SIZE_MASK;
    unsigned blocks = (s->trnmod & SDHC_TRNS_MULTI) ? MAX(s->blkcnt, 1) : 1;
    uint8_t buf[BLOCK_SIZE_MASK + 1];

    trace_sdhci_error("data error on a read (data-crc-error input or "
                      "inject-error)");
    while (blocks-- && sdbus_data_ready(&s->sdbus)) {
        sdbus_read_data(&s->sdbus, buf, blk_size);
    }
    s->prnsts &= ~(SDHC_DOING_READ | SDHC_DAT_LINE_ACTIVE |
                   SDHC_DATA_INHIBIT | SDHC_DATA_AVAILABLE);
    sdhci_set_error(s, err);
    if (err != SDHC_EIS_TUNING) {
        sdhci_acmd12_not_exec(s);
    }
    sdhci_update_irq(s);
}

/*
 * TI K3: Data Timeout Error on a read whose data does not come (TI J784S4
 * TRM 12.3.6.4.1.5; sheets 159/160 TIMEOUT_CONTROL COUNTER_VALUE "0000 -
 * TMCLK * 2^13 ... 1110 - TMCLK * 2^27", ERROR_INTR_STS[4] "4. Read Data
 * Timeout"). TMCLK is the host's 1 ms timer (sheets 160/161 mmc_sscfg
 * CTL_CFG_2 TIMEOUTCLKFREQ: "Internally the 1msec Timer is used for
 * Timeout Detection. The 1msec Timer is generated from the xin_clk"):
 * CAPABILITIES TIMEOUT_CLK_FREQ/UNIT only report it. The interval is taken
 * when the command ends.
 * HW-VERIFY(mmc): COUNTER_VALUE Fh (reserved) counts as Eh, TMCLK * 2^27; TI: TIMEOUT_CONTROL COUNTER_VALUE "1111 - Reserved", what the host does with it not said; check: U-Boot on the EVM with an SD card in MMCSD1, after `mmc dev 1`: `mw.b 0x04fb002e 0xf; mw.w 0x04fb0004 0x40; mw.w 0x04fb0006 1; mw.l 0x04fb0008 <RCA << 16>; mw.l 0x04fb000c 0x0d3a0010` (CMD13 with Data Present, read), wait a minute, `md.w 0x04fb0032 1`: the model is right if bit 4 still reads 0 (Eh waits 37 h), wrong if it is 1 (a short interval); `mw.b 0x04fb002f 4` ends the wait
 */
static int64_t sdhci_data_timeout_ns(SDHCIState *s)
{
    unsigned cv = MIN(s->timeoutcon & 0xf, 0xe);

    return (int64_t)(1ULL << (13 + cv)) * SCALE_MS;
}

static void sdhci_wait_read_data(SDHCIState *s)
{
    s->prnsts |= SDHC_DATA_INHIBIT | SDHC_DAT_LINE_ACTIVE;
    timer_mod(s->data_timeout_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              sdhci_data_timeout_ns(s));
}

static void sdhci_data_timeout_expire(void *opaque)
{
    SDHCIState *s = opaque;

    if (s->prnsts & SDHC_DATA_INHIBIT) {
        sdhci_fail_read(s, SDHC_EIS_DATATIMEOUT);
    }
}

/*
 * "inject-error" on the DAT lines of a write: the data never reaches the
 * card (it stays in its receive state, as after a real line fault; the
 * driver's error recovery sends CMD12), the transfer ends with the error
 * and no Transfer Complete.
 */
static void sdhci_fail_write(SDHCIState *s, uint16_t err)
{
    trace_sdhci_error("data error on a write (inject-error)");
    s->prnsts &= ~(SDHC_DOING_WRITE | SDHC_DAT_LINE_ACTIVE |
                   SDHC_DATA_INHIBIT | SDHC_SPACE_AVAILABLE);
    sdhci_set_error(s, err);
    sdhci_acmd12_not_exec(s);
    sdhci_update_irq(s);
}

/*
 * TI K3 HS400 (Host Control 2 1.8 V, UHS Mode Select 5, TI's Preset Value
 * 8) is an 8-bit DDR mode only (J784S4 TRM SPRUJ52E 12.3.6.1.1 lists HS400
 * at 8 bits and no other width): with Host Control 1 Extended Data
 * Transfer Width 0 (a 1- or 4-bit bus) the host does not move data in it.
 * HW-VERIFY(mmc): MMCSD0 in HS400 with a 4-bit (or 1-bit) bus ends every
 * data transfer, read or write, with a Data CRC Error (ERROR_INTR_STS bit
 * 5) and no Buffer Read Ready / Transfer Complete; reads drop the card's
 * data, writes never reach the card; commands without data still work;
 * TI: 12.3.6.1.1 lists HS400 only at 8 bits, silent on what the host does
 * at another width; check: U-Boot on the EVM, `mmc dev 0` in HS400
 * (`mmc info`: "Mode: HS400"), `md.b 0x04f80028 1` (Host Control 1),
 * write it back with bit 5 cleared (`mw.b 0x04f80028 <value & ~0x20>`),
 * `mmc read 0x90000000 0 1`, then `md.w 0x04f80032 1`: the
 * model is right if the read fails and bit 5 reads 1 (other effects seen
 * there, e.g. a Data Timeout or garbled data: change this)
 */
static bool sdhci_ti_hs400_narrow(SDHCIState *s)
{
    return s->ti_k3 && FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, V18_ENA) &&
           FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, UHS_MODE_SEL) == 5 &&
           !(s->hostctl1 & SDHC_CTRL_8BITBUS);
}

static void sdhci_set_data_crc_error(void *opaque, int n, int level)
{
    SDHCIState *s = opaque;

    s->data_crc_error = level;
}

static void sdhci_send_command(SDHCIState *s)
{
    SDRequest request;
    uint8_t response[16];
    size_t rlen;
    bool timeout = false;
    bool tuning_cmd;
    uint16_t rsp_err;

    if (!s->ti_k3) {
        s->errintsts = 0;
    }
    /*
     * TI K3: ERROR_INTR_STS bits 12:0 are R/W1TC (sheets 159/160): a new
     * command leaves them set, only a 1 written to a bit, Software Reset
     * For CMD Line (the response errors) or For All clears them.
     *
     * The Auto CMD Error Status register holds valid contents only while
     * Auto CMD Error (Error Interrupt Status bit 8) is 1, and clearing
     * that bit may clear it too (the SD Host Controller Version 4 rule,
     * which TI's sheets 159/160 ERROR_INTR_STS[8] repeat): a new
     * command clears it only when Auto CMD Error is 0. Without ti-k3 the
     * line above has just cleared Auto CMD Error, so the register is
     * cleared by every command as before.
     * HW-VERIFY(mmc): while Auto CMD Error stays 1 a new command (the
     * recovery CMD12) leaves AUTOCMD_ERR_STS as it is, and after the bit
     * is cleared the next command clears the register; TI: TRM
     * 12.3.6.4.1.10.2 has software look at AUTOCMD_ERR_STS a second time
     * (step 10) after sending CMD12 (step 8); sheets 159/160
     * ERROR_INTR_STS[8] allow it to be cleared along with the bit, or
     * some other behaviour;
     * check: U-Boot prompt on the EVM, MMCSD0 idle after `mmc dev 0`:
     * `mw.w 0x04f80050 2` (FORCE_EVNT_ACMD_ERR_STS), `md.w 0x04f8003c 1`
     * reads 0002, `mw.l 0x04f80008 0x10000`, `mw.l 0x04f8000c
     * 0x0d1a0000` (CMD13): the model is right if `md.w 0x04f8003c 1`
     * still reads 0002, and reads 0000 after `mw.w 0x04f80032 0x100` and
     * the CMD13 again
     */
    if (!(s->errintsts & SDHC_EIS_CMD12ERR)) {
        s->acmd12errsts = 0;
    }
    s->gap_paused = false;
    /* "inject-error": the faults this command meets on the bus */
    s->inject_now = s->inject_error;
    s->inject_error = 0;
    if ((s->trnmod & (SDHC_TRNS_ACMD12 | SDHC_TRNS_ACMD23)) ==
            SDHC_TRNS_ACMD23 &&
        (s->trnmod & SDHC_TRNS_MULTI) &&
        (s->cmdreg & SDHC_CMD_DATA_PRESENT)) {
        if (s->inject_now & SDHC_EIS_CMD12ERR) {
            /* an Auto CMD23 error: the command is not issued */
            uint16_t acmd_err = sdhci_inject_acmd_bits(s);

            s->inject_now = 0;
            s->acmd12errsts |= acmd_err;
            sdhci_set_error(s, SDHC_EIS_CMD12ERR);
            sdhci_update_irq(s);
            return;
        }
        sdhci_send_auto_cmd23(s);
    }
    request.cmd = s->cmdreg >> 8;
    request.arg = s->argument;
    /*
     * TI K3: "CMD19 response errors are not indicated while tuning is
     * performed" (TRM 12.3.6.4.2.3.3): the tuning command (CMD19, eMMC
     * CMD21) with Execute Tuning 1 reports no response error; the tuning
     * block on the DAT lines is all the procedure looks at.
     */
    tuning_cmd = s->ti_k3 &&
                 FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, EXECUTE_TUNING) &&
                 (request.cmd == 19 || request.cmd == 21);

    trace_sdhci_send_command(request.cmd, request.arg);
    if (s->inject_now & SDHC_EIS_CMDTIMEOUT) {
        rlen = 0;       /* the card does not answer (and did not hear) */
    } else {
        rlen = sdhci_bus_command(s, &request, response, sizeof(response));
    }
    /*
     * TI K3: the host checks a response's CRC only with COMMAND
     * CMD_CRC_CHK_ENA 1 and its index only with CMD_INDEX_CHK_ENA 1
     * (sheets 159/160 COMMAND; TRM 12.3.6.4.1.6 step 4: a bad CRC of the
     * CMD8 response gives Command CRC Error): with the check off a
     * response with a bad CRC or index is taken as it is, no error.
     */
    rsp_err = s->inject_now & SDHC_EIS_CMD_LINE & ~SDHC_EIS_CMDTIMEOUT;
    if (s->ti_k3 && !(s->cmdreg & TI_K3_CMD_CRC_CHK)) {
        rsp_err &= ~SDHC_EIS_CMDCRC;
    }
    if (s->ti_k3 && !(s->cmdreg & TI_K3_CMD_IDX_CHK)) {
        rsp_err &= ~SDHC_EIS_CMDIDX;
    }
    if (rsp_err && (s->cmdreg & SDHC_CMD_RESPONSE) && !tuning_cmd) {
        /* a response that fails its CRC, end bit or index check */
        timeout = true;
        sdhci_set_error(s, rsp_err);
    } else if (s->cmdreg & SDHC_CMD_RESPONSE) {
        if (rlen == 4) {
            s->rspreg[0] = ldl_be_p(response);
            s->rspreg[1] = s->rspreg[2] = s->rspreg[3] = 0;
            trace_sdhci_response4(s->rspreg[0]);
            /*
             * TI K3: the host checks an R1 or R5 response for the error
             * bits sheets 159/160 TRANSFER_MODE RESP_TYPE list: Response
             * Error (ERROR_INTR_STS[11]; TRM 12.3.6.4.1.7.1.2)
             */
            if (s->ti_k3 && (s->trnmod & TI_K3_TRNS_RESP_CHK) &&
                (s->rspreg[0] & ((s->trnmod & TI_K3_TRNS_RESP_R5) ?
                                 TI_K3_R5_CHECKED : TI_K3_R1_CHECKED))) {
                sdhci_set_error(s, SDHC_EIS_RESP);
            }
        } else if (rlen == 16) {
            s->rspreg[0] = ldl_be_p(&response[11]);
            s->rspreg[1] = ldl_be_p(&response[7]);
            s->rspreg[2] = ldl_be_p(&response[3]);
            s->rspreg[3] = (response[0] << 16) | (response[1] << 8) |
                            response[2];
            trace_sdhci_response16(s->rspreg[3], s->rspreg[2],
                                   s->rspreg[1], s->rspreg[0]);
        } else {
            timeout = true;
            trace_sdhci_error("timeout waiting for command response");
            if ((s->errintstsen & SDHC_EISEN_CMDTIMEOUT) && !tuning_cmd) {
                s->errintsts |= SDHC_EIS_CMDTIMEOUT;
                s->norintsts |= SDHC_NIS_ERR;
            }
        }

        if (!timeout && (s->inject_now & SDHC_EIS_DATATIMEOUT) &&
            !(s->cmdreg & SDHC_CMD_DATA_PRESENT) &&
            (s->cmdreg & SDHC_CMD_RESPONSE) == SDHC_CMD_RSP_WITH_BUSY) {
            /*
             * "inject-error" Data Timeout on a command with busy and no
             * data (R1b, CMD12 among them): the card holds DAT0 busy past
             * the timeout, so the host ends the command with Data Timeout
             * Error and no Transfer Complete (sheets 159/160
             * ERROR_INTR_STS DATA_TIMEOUT: busy timeout of R1b; TRM
             * 12.3.6.4.1.10.2 step 5: a recovery CMD12 with only this
             * error is recoverable). The card model's own busy ends at
             * once.
             */
            s->inject_now &= ~SDHC_EIS_DATATIMEOUT;
            sdhci_set_error(s, SDHC_EIS_DATATIMEOUT);
        } else if (!(s->quirks & SDHCI_QUIRK_NO_BUSY_IRQ) &&
            (s->norintstsen & SDHC_NISEN_TRSCMP) &&
            (s->cmdreg & SDHC_CMD_RESPONSE) == SDHC_CMD_RSP_WITH_BUSY) {
            s->norintsts |= SDHC_NIS_TRSCMP;
        }
    }

    /*
     * HW-VERIFY(mmc): TRANSFER_MODE RESP_INTR_DIS 1 keeps the Command
     * Complete status itself at 0, not only its interrupt; TI: sheets
     * 159/160 say the bit turns off the Command Complete interrupt
     * whatever the Command Complete signal enable holds, and TRM
     * 12.3.6.4.1.7.1.2 step 1 then skips the wait for Command Complete;
     * check: U-Boot on
     * the EVM, MMCSD0 idle after `mmc dev 0`: `mw.l 0x04f80008 0x10000`,
     * `mw.l 0x04f8000c 0x0d1a0100` (CMD13 with RESP_INTR_DIS), then
     * `md.w 0x04f80030 1`: the model is right if bit 0 reads 0
     */
    if ((s->norintstsen & SDHC_NISEN_CMDCMP) &&
        !(s->ti_k3 && (s->trnmod & TI_K3_TRNS_RESP_INT_DIS))) {
        s->norintsts |= SDHC_NIS_CMDCMP;
    }

    sdhci_update_irq(s);

    if (!timeout && (s->blksize & BLOCK_SIZE_MASK) &&
        (s->cmdreg & SDHC_CMD_DATA_PRESENT)) {
        uint16_t dat_err = s->inject_now & SDHC_EIS_DAT_LINE;

        s->data_count = 0;
        s->adma_idle_descs = 0;
        if (s->data_crc_error && (s->trnmod & SDHC_TRNS_READ)) {
            dat_err |= SDHC_EIS_DATACRC;
        }
        if (sdhci_ti_hs400_narrow(s)) {
            dat_err |= SDHC_EIS_DATACRC;
        }
        if (FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, EXECUTE_TUNING) &&
            (s->inject_now & SDHC_EIS_TUNING)) {
            /* the tuning circuit fails: the procedure ends unsuccessful */
            s->hostctl2 &= ~(R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK |
                             R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK);
            sdhci_fail_read(s, SDHC_EIS_TUNING);
        } else if (dat_err && (s->trnmod & SDHC_TRNS_READ)) {
            sdhci_fail_read(s, dat_err);
        } else if (dat_err) {
            sdhci_fail_write(s, dat_err);
        } else if (s->ti_k3 && (s->trnmod & SDHC_TRNS_READ) &&
                   !tuning_cmd && !s->adma3_active &&
                   !sdbus_data_ready(&s->sdbus)) {
            /* the card answered but sends no data: Read Data Timeout */
            sdhci_wait_read_data(s);
        } else {
            sdhci_data_transfer(s);
        }
    }
}

/* the Auto CMD12's errors: AUTOCMD_ERR_STS and ERROR_INTR_STS AUTO_CMD */
static void sdhci_acmd_report(SDHCIState *s, uint16_t acmd_err)
{
    if (acmd_err) {
        s->acmd12errsts |= acmd_err;
        if (s->errintstsen & SDHC_EISEN_CMD12ERR) {
            s->errintsts |= SDHC_EIS_CMD12ERR;
            s->norintsts |= SDHC_NIS_ERR;
        }
    }
}

static void sdhci_end_transfer(SDHCIState *s)
{
    /* Automatically send CMD12 to stop transfer if AutoCMD12 enabled */
    if ((s->trnmod & SDHC_TRNS_ACMD12) != 0) {
        SDRequest request;
        uint8_t response[16];
        size_t rlen;

        request.cmd = 0x0C;
        request.arg = 0;
        uint16_t acmd_err = 0;

        trace_sdhci_end_transfer(request.cmd, request.arg);
        if (s->inject_now & SDHC_EIS_CMD12ERR) {
            /* "inject-error": the Auto CMD12's fault on the bus */
            acmd_err = sdhci_inject_acmd_bits(s);
        }
        if (acmd_err & R_SDHC_ACMD12ERRSTS_TIMEOUT_ERR_MASK) {
            rlen = 0;   /* no response to the Auto CMD12 */
        } else {
            /* a CRC, end bit or index error: the card got the CMD12 */
            rlen = sdhci_bus_command(s, &request, response,
                                     sizeof(response));
        }
        s->inject_now = 0;
        if (rlen == 4) {
            /* Auto CMD12 response goes to the upper Response register */
            s->rspreg[3] = ldl_be_p(response);
        } else {
            trace_sdhci_error("timeout waiting for Auto CMD12 response");
            acmd_err |= R_SDHC_ACMD12ERRSTS_TIMEOUT_ERR_MASK;
        }
        if (s->ti_k3 && s->cmd_line_ns) {
            /* the Auto CMD12 takes cmd_line_ns on the CMD line */
            s->acmd_on_line = true;
            s->acmd_line_err = acmd_err;
            timer_mod(s->acmd_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      s->cmd_line_ns);
        } else {
            sdhci_acmd_report(s, acmd_err);
        }
    }

    s->prnsts &= ~(SDHC_DOING_READ | SDHC_DOING_WRITE |
            SDHC_DAT_LINE_ACTIVE | SDHC_DATA_INHIBIT |
            SDHC_SPACE_AVAILABLE | SDHC_DATA_AVAILABLE);

    if (s->norintstsen & SDHC_NISEN_TRSCMP) {
        s->norintsts |= SDHC_NIS_TRSCMP;
    }

    s->sdma_boundary_paused = false;
    s->gap_paused = false;
    /*
     * A Stop At Block Gap Request that had not taken effect when the last
     * block went is not accepted: the transaction ends normally and the
     * next one starts without it (TI J784S4 TRM 12.3.6.4.1.12.3/.4,
     * figures 12-206 and 12-209)
     */
    s->stopped_state = sdhc_not_stopped;
    sdhci_update_irq(s);
    if (s->adma3_active) {
        sdhci_adma3_next(s);
    }
}

/*
 * Stop At Block Gap Request took effect: the transfer rests at the gap
 * with Transfer Complete (SD Host Controller spec; TI J784S4 TRM
 * 12.3.6.4.1.12.3, sheets 159/160 BLOCK_GAP_CONTROL, NORMAL_INTR_STS
 * XFER_COMPLETE second case). No Auto CMD12 goes out: the card stays in
 * its data state, and Continue Request restarts the transfer.
 */
static void sdhci_gap_pause(SDHCIState *s)
{
    s->prnsts &= ~(SDHC_DOING_READ | SDHC_DOING_WRITE |
                   SDHC_DAT_LINE_ACTIVE | SDHC_DATA_INHIBIT |
                   SDHC_SPACE_AVAILABLE | SDHC_DATA_AVAILABLE);
    if (s->norintstsen & SDHC_NISEN_TRSCMP) {
        s->norintsts |= SDHC_NIS_TRSCMP;
    }
    s->gap_paused = true;
    sdhci_update_irq(s);
}

/*
 * Programmed i/o data transfer
 */

/* Fill host controller's read buffer with BLKSIZE bytes of data from card */
static void sdhci_read_block_from_card(SDHCIState *s)
{
    const uint16_t blk_size = s->blksize & BLOCK_SIZE_MASK;

    if ((s->trnmod & SDHC_TRNS_MULTI) &&
            (s->trnmod & SDHC_TRNS_BLK_CNT_EN) && (s->blkcnt == 0)) {
        return;
    }

    if (!FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, EXECUTE_TUNING) ||
        s->tuning_count > 1) {
        /*
         * Device is not in tuning, or the tuning procedure takes more
         * than one tap: the host receives the tuning block (and compares
         * it, which here always matches), so the card is back in Transfer
         * state for the next tap's command
         */
        sdbus_read_data(&s->sdbus, s->fifo_buffer, blk_size);
    }

    if (FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, EXECUTE_TUNING)) {
        /*
         * Device is in tuning: the procedure ends after its last tap.
         * TI K3: "Host Controller resets Execute Tuning to 0 when tuning
         * is completed or tuning is not completed within 40 times" (TRM
         * 12.3.6.4.2.3.3): a procedure of more taps (CTL_CFG_1
         * TUNINGCOUNT) than 40 tuning commands reach ends unsuccessful
         * at the 40th, Sampling Clock Select kept 0 (the fixed clock).
         * HW-VERIFY(mmc): the tuning circuit is taken to need one tuning command per tap of CTL_CFG_1 TUNINGCOUNT, so a TUNINGCOUNT over 40 (28h) ends the procedure unsuccessful at the 40th command; TI: TRM 12.3.6.4.2.3.3 gives the 40-command limit, sheet CTL_CFG_1 TUNINGCOUNT "Number of Taps (Phases) of the RX clock", nothing on how many tuning commands the taps take; check: on the EVM set 04F88010h TUNINGCOUNT to 3Fh, run Execute Tuning with CMD21 in HS200 and count the commands until EXECUTE_TUNING reads 0, then read SAMPLING_CLK_SELECT
         */
        if (s->ti_k3 && s->tuning_count > TI_K3_TUNING_MAX_CMDS &&
            s->tuning_count - s->tuning_left + 1 >= TI_K3_TUNING_MAX_CMDS) {
            s->hostctl2 &= ~(R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK |
                             R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK);
        } else if (s->tuning_left > 1) {
            s->tuning_left--;
        } else {
            s->hostctl2 &= ~R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK;
            s->hostctl2 |= R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK;
        }
        s->prnsts &= ~(SDHC_DAT_LINE_ACTIVE | SDHC_DOING_READ |
                       SDHC_DATA_INHIBIT);
        /*
         * Each tuning block ends in Buffer Read Ready, the only interrupt
         * of the tuning procedure (TI: sheets 159/160 HOST_CONTROL2
         * EXECUTE_TUNING; Linux __sdhci_execute_tuning() waits for
         * SDHCI_INT_DATA_AVAIL per CMD19/CMD21). The block is not put in
         * the buffer: the host's tuning circuit takes it.
         */
        if (s->ti_k3 && (s->norintstsen & SDHC_NISEN_RBUFRDY)) {
            s->norintsts |= SDHC_NIS_RBUFRDY;
        }
        goto read_done;
    }

    /* New data now available for READ through Buffer Port Register */
    s->prnsts |= SDHC_DATA_AVAILABLE;
    if (s->norintstsen & SDHC_NISEN_RBUFRDY) {
        s->norintsts |= SDHC_NIS_RBUFRDY;
    }

    /* Clear DAT line active status if that was the last block */
    if ((s->trnmod & SDHC_TRNS_MULTI) == 0 ||
            ((s->trnmod & SDHC_TRNS_MULTI) && s->blkcnt == 1)) {
        s->prnsts &= ~SDHC_DAT_LINE_ACTIVE;
    }

    /*
     * If stop at block gap request was set and it's not the last block of
     * data - generate Block Event interrupt
     */
    if (s->stopped_state == sdhc_gap_read && (s->trnmod & SDHC_TRNS_MULTI) &&
            s->blkcnt != 1)    {
        s->prnsts &= ~SDHC_DAT_LINE_ACTIVE;
        if (s->norintstsen & SDHC_EISEN_BLKGAP) {
            s->norintsts |= SDHC_EIS_BLKGAP;
        }
    }

read_done:
    sdhci_update_irq(s);
}

/* Read @size byte of data from host controller @s BUFFER DATA PORT register */
static uint32_t sdhci_read_dataport(SDHCIState *s, unsigned size)
{
    uint32_t value = 0;
    int i;

    /* first check that a valid data exists in host controller input buffer */
    if ((s->prnsts & SDHC_DATA_AVAILABLE) == 0) {
        trace_sdhci_error("read from empty buffer");
        return 0;
    }

    for (i = 0; i < size; i++) {
        assert(s->data_count < s->buf_maxsz);
        value |= s->fifo_buffer[s->data_count] << i * 8;
        s->data_count++;
        /* check if we've read all valid data (blksize bytes) from buffer */
        if ((s->data_count) >= (s->blksize & BLOCK_SIZE_MASK)) {
            trace_sdhci_read_dataport(s->data_count);
            s->prnsts &= ~SDHC_DATA_AVAILABLE; /* no more data in a buffer */
            s->data_count = 0;  /* next buff read must start at position [0] */

            if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
                s->blkcnt--;
            }

            /* if that was the last block of data */
            if ((s->trnmod & SDHC_TRNS_MULTI) == 0 ||
                ((s->trnmod & SDHC_TRNS_BLK_CNT_EN) && (s->blkcnt == 0))) {
                sdhci_end_transfer(s);
            } else if (s->stopped_state == sdhc_gap_read &&
                       !(s->prnsts & SDHC_DAT_LINE_ACTIVE)) {
                /* stop at gap request */
                sdhci_gap_pause(s);
            } else { /* if there are more data, read next block from card */
                sdhci_read_block_from_card(s);
            }
            break;
        }
    }

    return value;
}

/* Write data from host controller FIFO to card */
static void sdhci_write_block_to_card(SDHCIState *s)
{
    if (s->prnsts & SDHC_SPACE_AVAILABLE) {
        if (s->norintstsen & SDHC_NISEN_WBUFRDY) {
            s->norintsts |= SDHC_NIS_WBUFRDY;
        }
        sdhci_update_irq(s);
        return;
    }

    if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
        if (s->blkcnt == 0) {
            return;
        } else {
            s->blkcnt--;
        }
    }

    sdbus_write_data(&s->sdbus, s->fifo_buffer, s->blksize & BLOCK_SIZE_MASK);

    /* Next data can be written through BUFFER DATORT register */
    s->prnsts |= SDHC_SPACE_AVAILABLE;

    /* Finish transfer if that was the last block of data */
    if ((s->trnmod & SDHC_TRNS_MULTI) == 0 ||
            ((s->trnmod & SDHC_TRNS_MULTI) &&
            (s->trnmod & SDHC_TRNS_BLK_CNT_EN) && (s->blkcnt == 0))) {
        sdhci_end_transfer(s);
    } else if (s->stopped_state == sdhc_gap_write &&
               (s->trnmod & SDHC_TRNS_MULTI)) {
        /* Block Gap Event if requested and not the last block: rest there */
        if (s->norintstsen & SDHC_EISEN_BLKGAP) {
            s->norintsts |= SDHC_EIS_BLKGAP;
        }
        sdhci_gap_pause(s);
    } else if (s->norintstsen & SDHC_NISEN_WBUFRDY) {
        s->norintsts |= SDHC_NIS_WBUFRDY;
    }

    sdhci_update_irq(s);
}

/*
 * Write @size bytes of @value data to host controller @s Buffer Data Port
 * register
 */
static void sdhci_write_dataport(SDHCIState *s, uint32_t value, unsigned size)
{
    unsigned i;

    /* Check that there is free space left in a buffer */
    if (!(s->prnsts & SDHC_SPACE_AVAILABLE)) {
        trace_sdhci_error("Can't write to data buffer: buffer full");
        return;
    }

    for (i = 0; i < size; i++) {
        assert(s->data_count < s->buf_maxsz);
        s->fifo_buffer[s->data_count] = value & 0xFF;
        s->data_count++;
        value >>= 8;
        if (s->data_count >= (s->blksize & BLOCK_SIZE_MASK)) {
            trace_sdhci_write_dataport(s->data_count);
            s->data_count = 0;
            s->prnsts &= ~SDHC_SPACE_AVAILABLE;
            if (s->prnsts & SDHC_DOING_WRITE) {
                sdhci_write_block_to_card(s);
            }
        }
    }
}

/*
 * Single DMA data transfer
 */

static bool sdhci_version4_enabled(SDHCIState *s)
{
    return FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, VERSION4);
}

static bool sdhci_64bit_addressing_enabled(SDHCIState *s)
{
    return FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, ADDRESSING_64);
}

static uint64_t sdhci_sdma_address(SDHCIState *s)
{
    if (!sdhci_version4_enabled(s)) {
        return s->sdmasysad;
    }

    return sdhci_64bit_addressing_enabled(s) ?
           s->admasysaddr : (uint32_t)s->admasysaddr;
}

static void sdhci_advance_sdma_address(SDHCIState *s, uint32_t bytes)
{
    if (!sdhci_version4_enabled(s)) {
        s->sdmasysad += bytes;
    } else if (sdhci_64bit_addressing_enabled(s)) {
        s->admasysaddr += bytes;
    } else {
        uint32_t address = s->admasysaddr;

        address += bytes;
        s->admasysaddr = (s->admasysaddr & 0xffffffff00000000ULL) |
                         address;
    }
}

/*
 * The attributes of a DMA access: with "requester-id-rd"/"-wr" 0 (the
 * default) exactly as before (MEMTXATTRS_UNSPECIFIED, or memory only for
 * ADMA data); otherwise they carry that requester id (a SoC's way to name
 * the master on its bus, e.g. TI K3's Route ID).
 */
static MemTxAttrs sdhci_dma_attrs(SDHCIState *s, bool is_write, bool memory)
{
    uint16_t id = is_write ? s->requester_id_wr : s->requester_id_rd;
    MemTxAttrs attrs = memory ? (MemTxAttrs){ .memory = true }
                              : MEMTXATTRS_UNSPECIFIED;

    if (id) {
        attrs.unspecified = false;
        attrs.requester_id = id;
    }
    return attrs;
}

/* Multi block SDMA transfer */
static void sdhci_sdma_transfer_multi_blocks(SDHCIState *s)
{
    bool page_aligned = false;
    unsigned int begin;
    const uint16_t block_size = s->blksize & BLOCK_SIZE_MASK;
    uint32_t boundary_chk = 1 << (((s->blksize & ~BLOCK_SIZE_MASK) >> 12) + 12);
    uint64_t sdma_address = sdhci_sdma_address(s);
    uint32_t boundary_count = boundary_chk - (sdma_address % boundary_chk);

    if (!(s->trnmod & SDHC_TRNS_BLK_CNT_EN) || !s->blkcnt) {
        qemu_log_mask(LOG_UNIMP, "infinite transfer is not supported\n");
        return;
    }

    /*
     * XXX: Some sd/mmc drivers (for example, u-boot-slp) do not account for
     * possible stop at page boundary if initial address is not page aligned,
     * allow them to work properly
     *
     * TI K3: the transfer waits at every boundary whatever the start
     * address (sheets 159/160 BLOCK_SIZE SDMA_BUF_SIZE: "The DMA transfer
     * shall wait at the every boundary specified by these fields and the
     * HC generates the DMA Interrupt"; TRM SPRUJ52E 12.3.6.4.1.7.2.2).
     * TI's U-Boot and Linux continue from the next boundary
     * (sdhci_transfer_data(), sdhci_data_irq()).
     */
    if ((sdma_address % boundary_chk) == 0 || s->ti_k3) {
        page_aligned = true;
    }

    s->prnsts |= SDHC_DATA_INHIBIT | SDHC_DAT_LINE_ACTIVE;
    if (s->trnmod & SDHC_TRNS_READ) {
        s->prnsts |= SDHC_DOING_READ;
        while (s->blkcnt) {
            if (s->data_count == 0) {
                sdbus_read_data(&s->sdbus, s->fifo_buffer, block_size);
            }
            begin = s->data_count;
            if (((boundary_count + begin) < block_size) && page_aligned) {
                s->data_count = boundary_count + begin;
                boundary_count = 0;
             } else {
                s->data_count = block_size;
                boundary_count -= block_size - begin;
                if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
                    s->blkcnt--;
                }
            }
            dma_memory_write(s->dma_as, sdhci_sdma_address(s),
                             &s->fifo_buffer[begin],
                             s->data_count - begin,
                             sdhci_dma_attrs(s, true, false));
            sdhci_advance_sdma_address(s, s->data_count - begin);
            if (s->data_count == block_size) {
                s->data_count = 0;
            }
            if (page_aligned && boundary_count == 0) {
                break;
            }
        }
    } else {
        s->prnsts |= SDHC_DOING_WRITE;
        while (s->blkcnt) {
            begin = s->data_count;
            if (((boundary_count + begin) < block_size) && page_aligned) {
                s->data_count = boundary_count + begin;
                boundary_count = 0;
             } else {
                s->data_count = block_size;
                boundary_count -= block_size - begin;
            }
            dma_memory_read(s->dma_as, sdhci_sdma_address(s),
                            &s->fifo_buffer[begin],
                            s->data_count - begin,
                            sdhci_dma_attrs(s, false, false));
            sdhci_advance_sdma_address(s, s->data_count - begin);
            if (s->data_count == block_size) {
                sdbus_write_data(&s->sdbus, s->fifo_buffer, block_size);
                s->data_count = 0;
                if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
                    s->blkcnt--;
                }
            }
            if (page_aligned && boundary_count == 0) {
                break;
            }
        }
    }

    /*
     * TI K3: DMA Interrupt only for a stop at a boundary, not at the end
     * of the transfer (sheets 159/160 NORMAL_INTR_STS DMA_INTERRUPT: set
     * "if the HC detects the Host DMA Buffer Boundary"; Transfer Complete
     * has the higher priority)
     */
    if ((s->norintstsen & SDHC_NISEN_DMA) && (!s->ti_k3 || s->blkcnt)) {
        s->norintsts |= SDHC_NIS_DMA;
    }

    if (s->blkcnt == 0) {
        sdhci_end_transfer(s);
    } else {
        s->sdma_boundary_paused = true;
        sdhci_update_irq(s);
    }
}

/* single block SDMA transfer */
static void sdhci_sdma_transfer_single_block(SDHCIState *s)
{
    uint32_t datacnt = s->blksize & BLOCK_SIZE_MASK;

    if (s->trnmod & SDHC_TRNS_READ) {
        sdbus_read_data(&s->sdbus, s->fifo_buffer, datacnt);
        dma_memory_write(s->dma_as, sdhci_sdma_address(s),
                         s->fifo_buffer, datacnt,
                         sdhci_dma_attrs(s, true, false));
    } else {
        dma_memory_read(s->dma_as, sdhci_sdma_address(s),
                        s->fifo_buffer, datacnt,
                        sdhci_dma_attrs(s, false, false));
        sdbus_write_data(&s->sdbus, s->fifo_buffer, datacnt);
    }
    s->blkcnt--;

    if ((s->norintstsen & SDHC_NISEN_DMA) && !s->ti_k3) {
        s->norintsts |= SDHC_NIS_DMA;
    }

    sdhci_end_transfer(s);
}

static void sdhci_sdma_transfer(SDHCIState *s)
{
    if ((s->blkcnt == 1) || !(s->trnmod & SDHC_TRNS_MULTI)) {
        sdhci_sdma_transfer_single_block(s);
    } else {
        sdhci_sdma_transfer_multi_blocks(s);
    }
}

static bool sdhci_sdma_transfer_active(SDHCIState *s)
{
    return TRANSFERRING_DATA(s->prnsts) &&
            (s->trnmod & SDHC_TRNS_DMA) &&
            s->blkcnt &&
            (s->blksize & BLOCK_SIZE_MASK) &&
            SDHC_DMA_TYPE(s->hostctl1) == SDHC_CTRL_SDMA;
}

static void sdhci_resume_sdma_transfer(SDHCIState *s)
{
    s->sdma_boundary_paused = false;
    sdhci_sdma_transfer(s);
}

typedef struct ADMADescr {
    hwaddr addr;
    uint32_t length;
    uint8_t attr;
    uint8_t incr;
} ADMADescr;

/*
 * Version 4 ADMA2 Length Mode (Host Control 2 bit 10; TI sheets 159/160
 * HOST_CONTROL2 ADMA2_LEN_MODE "26-bit Data Length Mode"): the descriptor's
 * bits 15:6 are the upper ten bits of the length.
 * HW-VERIFY(mmc): in 26-bit Data Length Mode the ADMA2 descriptor's length
 * is {bits 15:6, bits 31:16} (upper ten bits in 15:6); TI: sheets 159/160
 * name the mode only and refer to the SD Host Controller specification
 * 4.10, which we do not hold: the layout is that specification's as
 * remembered; no TI driver enables the mode; check: on the EVM in U-Boot,
 * v4 mode with ADMA2_LEN_MODE 1 (`mw.w 0x04f8003e 0x1400`), one ADMA2
 * descriptor with bits 15:6 = 1 and length field 0 (64 KiB + 0): a
 * 128-block read completes without ADMA error if the model is right
 */
static uint32_t sdhci_adma2_length(SDHCIState *s, uint32_t lo, uint16_t len)
{
    if (s->ti_k3 && FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, VERSION4) &&
        FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, ADMA2_LENGTH)) {
        uint32_t l = (extract32(lo, 6, 10) << 16) | len;

        return l ? l : 64 * MiB;
    }
    return len;
}

static void get_adma_description_at(SDHCIState *s, hwaddr entry_addr,
                                    ADMADescr *dscr)
{
    uint32_t adma1 = 0;
    uint64_t adma2 = 0;
    uint16_t len16 = 0;

    switch (sdhci_get_dma_type(s)) {
    case SDHC_CTRL_ADMA2_32:
        dma_memory_read(s->dma_as, entry_addr, &adma2, sizeof(adma2),
                        sdhci_dma_attrs(s, false, false));
        adma2 = le64_to_cpu(adma2);
        /*
         * The spec does not specify endianness of descriptor table.
         * We currently assume that it is LE.
         */
        dscr->addr = (hwaddr)extract64(adma2, 32, 32) & ~0x3ull;
        dscr->length = sdhci_adma2_length(s, (uint32_t)adma2,
                                          extract64(adma2, 16, 16));
        dscr->attr = (uint8_t)extract64(adma2, 0, 7);
        dscr->incr = 8;
        break;
    case SDHC_CTRL_ADMA1_32:
        dma_memory_read(s->dma_as, entry_addr, &adma1, sizeof(adma1),
                        sdhci_dma_attrs(s, false, false));
        adma1 = le32_to_cpu(adma1);
        dscr->addr = (hwaddr)(adma1 & 0xFFFFF000);
        dscr->attr = (uint8_t)extract32(adma1, 0, 7);
        dscr->incr = 4;
        if ((dscr->attr & SDHC_ADMA_ATTR_ACT_MASK) == SDHC_ADMA_ATTR_SET_LEN) {
            dscr->length = (uint16_t)extract32(adma1, 12, 16);
        } else {
            dscr->length = 4 * KiB;
        }
        break;
    case SDHC_CTRL_ADMA2_64:
        dma_memory_read(s->dma_as, entry_addr, &adma1, 2,
                        sdhci_dma_attrs(s, false, false));
        adma1 = le32_to_cpu(adma1);
        dscr->attr = adma1 & 0xff;
        dma_memory_read(s->dma_as, entry_addr + 2, &len16, 2,
                        sdhci_dma_attrs(s, false, false));
        dscr->length = sdhci_adma2_length(s, adma1, le16_to_cpu(len16));
        dma_memory_read(s->dma_as, entry_addr + 4, &dscr->addr, 8,
                        sdhci_dma_attrs(s, false, false));
        dscr->addr = le64_to_cpu(dscr->addr);
        dscr->attr &= (uint8_t) ~0xC0;
        /* Version 4 pads 64-bit ADMA2 descriptors from 96 to 128 bits */
        dscr->incr = FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, VERSION4) ?
                     16 : 12;
        break;
    }
}

static void get_adma_description(SDHCIState *s, ADMADescr *dscr)
{
    get_adma_description_at(s, (hwaddr)s->admasysaddr, dscr);
}

/*
 * adma-unpaced: a chain that walks descriptors without moving data. The
 * ADMA stops in ST_FDS with ADMA System Address at the descriptor it
 * would have fetched, as for a descriptor without the Valid bit.
 */
static void sdhci_adma_loop_error(SDHCIState *s)
{
    trace_sdhci_error("ADMA chain moves no data (descriptor loop)");
    s->adma_idle_descs = 0;
    s->admaerr &= ~SDHC_ADMAERR_STATE_MASK;
    s->admaerr |= SDHC_ADMAERR_STATE_ST_FDS;
    if (s->errintstsen & SDHC_EISEN_ADMAERR) {
        s->errintsts |= SDHC_EIS_ADMAERR;
        s->norintsts |= SDHC_NIS_ERR;
    }
    sdhci_update_irq(s);
}

/* Advanced DMA data transfer */

static void sdhci_do_adma(SDHCIState *s)
{
    unsigned int begin, length;
    const uint16_t block_size = s->blksize & BLOCK_SIZE_MASK;
    ADMADescr dscr = {};
    MemTxResult res = MEMTX_ERROR;
    unsigned int max_descs;
    uint64_t moved = 0;

    if (s->trnmod & SDHC_TRNS_BLK_CNT_EN && !s->blkcnt) {
        /* Stop Multiple Transfer */
        sdhci_end_transfer(s);
        return;
    }

    /*
     * By default (upstream QEMU) at most SDHC_ADMA_DESCS_PER_DELAY
     * descriptors are handled per call, then the transfer is rescheduled
     * SDHC_TRANSFER_DELAY ns later on QEMU_CLOCK_VIRTUAL.
     *
     * With "adma-unpaced" the chain runs to completion (END or
     * blkcnt == 0) in one call, yielding to the guest only for a
     * descriptor with the INT attribute (handled at the end of the loop):
     * a bulk transfer that requests no interrupt then does not race a
     * guest-side transfer timeout across many virtual-clock round-trips.
     * A call handles at most SDHC_ADMA_UNPACED_DESCS descriptors or about
     * SDHC_ADMA_UNPACED_BYTES of data, then reschedules, so a long or
     * circular chain cannot hold the main loop. A chain that moves no
     * data (a LINK to itself, SDHC_ADMA_MAX_IDLE_DESCS LINK/NOP
     * descriptors in a row) or whose data access fails ends with an ADMA
     * error, as the spec's ADMA2 state machine stops on a bad descriptor:
     * ADMA Error Status gives the state, ADMAERR the interrupt. Off by
     * default: the pacing is guest-visible timing other machines have
     * always had, and they keep upstream's handling of these chains.
     */
    max_descs = s->adma_unpaced ? SDHC_ADMA_UNPACED_DESCS
                                : SDHC_ADMA_DESCS_PER_DELAY;
    for (unsigned int adma_descs = 0; ; adma_descs++) {
        if (adma_descs >= max_descs ||
            (s->adma_unpaced && moved >= SDHC_ADMA_UNPACED_BYTES)) {
            break;
        }
        s->admaerr &= ~SDHC_ADMAERR_LENGTH_MISMATCH;

        get_adma_description(s, &dscr);
        trace_sdhci_adma_loop(dscr.addr, dscr.length, dscr.attr);

        if ((dscr.attr & SDHC_ADMA_ATTR_VALID) == 0) {
            /* Indicate that error occurred in ST_FDS state */
            s->admaerr &= ~SDHC_ADMAERR_STATE_MASK;
            s->admaerr |= SDHC_ADMAERR_STATE_ST_FDS;

            /* Generate ADMA error interrupt */
            if (s->errintstsen & SDHC_EISEN_ADMAERR) {
                s->errintsts |= SDHC_EIS_ADMAERR;
                s->norintsts |= SDHC_NIS_ERR;
            }

            sdhci_update_irq(s);
            return;
        }

        length = dscr.length ? dscr.length : 64 * KiB;

        switch (dscr.attr & SDHC_ADMA_ATTR_ACT_MASK) {
        case SDHC_ADMA_ATTR_ACT_TRAN:  /* data transfer */
            s->prnsts |= SDHC_DATA_INHIBIT | SDHC_DAT_LINE_ACTIVE;
            if (s->trnmod & SDHC_TRNS_READ) {
                s->prnsts |= SDHC_DOING_READ;
                while (length) {
                    if (s->data_count == 0) {
                        sdbus_read_data(&s->sdbus, s->fifo_buffer, block_size);
                    }
                    begin = s->data_count;
                    if ((length + begin) < block_size) {
                        s->data_count = length + begin;
                        length = 0;
                     } else {
                        s->data_count = block_size;
                        length -= block_size - begin;
                    }
                    res = dma_memory_write(s->dma_as, dscr.addr,
                                           &s->fifo_buffer[begin],
                                           s->data_count - begin,
                                           sdhci_dma_attrs(s, true, true));
                    if (res != MEMTX_OK) {
                        break;
                    }
                    dscr.addr += s->data_count - begin;
                    if (s->data_count == block_size) {
                        s->data_count = 0;
                        if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
                            s->blkcnt--;
                            if (s->blkcnt == 0) {
                                break;
                            }
                        }
                    }
                }
            } else {
                s->prnsts |= SDHC_DOING_WRITE;
                while (length) {
                    begin = s->data_count;
                    if ((length + begin) < block_size) {
                        s->data_count = length + begin;
                        length = 0;
                     } else {
                        s->data_count = block_size;
                        length -= block_size - begin;
                    }
                    res = dma_memory_read(s->dma_as, dscr.addr,
                                          &s->fifo_buffer[begin],
                                          s->data_count - begin,
                                          sdhci_dma_attrs(s, false, true));
                    if (res != MEMTX_OK) {
                        break;
                    }
                    dscr.addr += s->data_count - begin;
                    if (s->data_count == block_size) {
                        sdbus_write_data(&s->sdbus, s->fifo_buffer, block_size);
                        s->data_count = 0;
                        if (s->trnmod & SDHC_TRNS_BLK_CNT_EN) {
                            s->blkcnt--;
                            if (s->blkcnt == 0) {
                                break;
                            }
                        }
                    }
                }
            }
            if (res != MEMTX_OK) {
                /*
                 * ADMA data is memory only: a buffer aimed at a register
                 * block or a hole is refused before any device sees it.
                 * With "dma-master" (a SoC's name for this master, unset
                 * by default) say who it was; one line per failed
                 * descriptor, the transfer stops there.
                 */
                if (s->dma_master) {
                    qemu_log_mask(LOG_GUEST_ERROR, "sdhci: ADMA data %s "
                                  "0x%" PRIx64 " by %s refused (%s), ADMA "
                                  "error\n",
                                  s->trnmod & SDHC_TRNS_READ ? "write to" :
                                  "read from", (uint64_t)dscr.addr,
                                  s->dma_master,
                                  res == MEMTX_ACCESS_ERROR ? "not RAM" :
                                  "bus error");
                }
                s->data_count = 0;
                if (s->errintstsen & SDHC_EISEN_ADMAERR) {
                    trace_sdhci_error("Set ADMA error flag");
                    s->errintsts |= SDHC_EIS_ADMAERR;
                    s->norintsts |= SDHC_NIS_ERR;
                }
                sdhci_update_irq(s);
                if (s->adma_unpaced) {
                    /*
                     * Stop in ST_TFR; upstream walks on and re-reads the
                     * same descriptor, which unpaced would do per call.
                     */
                    s->admaerr &= ~SDHC_ADMAERR_STATE_MASK;
                    s->admaerr |= SDHC_ADMAERR_STATE_ST_TFR;
                    return;
                }
            } else {
                s->admasysaddr += dscr.incr;
                moved += dscr.length ? dscr.length : 64 * KiB;
                s->adma_idle_descs = 0;
            }
            break;
        case SDHC_ADMA_ATTR_ACT_LINK:   /* link to next descriptor table */
            if (s->adma_unpaced && !(dscr.attr & SDHC_ADMA_ATTR_END) &&
                (dscr.addr == s->admasysaddr ||
                 ++s->adma_idle_descs >= SDHC_ADMA_MAX_IDLE_DESCS)) {
                sdhci_adma_loop_error(s);
                return;
            }
            s->admasysaddr = dscr.addr;
            trace_sdhci_adma("link", s->admasysaddr);
            break;
        default:
            if (s->adma_unpaced && !(dscr.attr & SDHC_ADMA_ATTR_END) &&
                ++s->adma_idle_descs >= SDHC_ADMA_MAX_IDLE_DESCS) {
                sdhci_adma_loop_error(s);
                return;
            }
            s->admasysaddr += dscr.incr;
            break;
        }

        if (dscr.attr & SDHC_ADMA_ATTR_INT) {
            trace_sdhci_adma("interrupt", s->admasysaddr);
            if (s->norintstsen & SDHC_NISEN_DMA) {
                s->norintsts |= SDHC_NIS_DMA;
            }

            if (sdhci_update_irq(s) && !(dscr.attr & SDHC_ADMA_ATTR_END)) {
                /* IRQ delivered, reschedule current transfer */
                break;
            }
        }

        /* ADMA transfer terminates if blkcnt == 0 or by END attribute */
        if (((s->trnmod & SDHC_TRNS_BLK_CNT_EN) &&
                    (s->blkcnt == 0)) || (dscr.attr & SDHC_ADMA_ATTR_END)) {
            trace_sdhci_adma_transfer_completed();
            if (length || ((dscr.attr & SDHC_ADMA_ATTR_END) &&
                (s->trnmod & SDHC_TRNS_BLK_CNT_EN) &&
                s->blkcnt != 0)) {
                trace_sdhci_error("SD/MMC host ADMA length mismatch");
                s->admaerr |= SDHC_ADMAERR_LENGTH_MISMATCH |
                        SDHC_ADMAERR_STATE_ST_TFR;
                if (s->errintstsen & SDHC_EISEN_ADMAERR) {
                    trace_sdhci_error("Set ADMA error flag");
                    s->errintsts |= SDHC_EIS_ADMAERR;
                    s->norintsts |= SDHC_NIS_ERR;
                }

                sdhci_update_irq(s);
            }
            sdhci_end_transfer(s);
            return;
        }

    }

    /* we have unfinished business - reschedule to continue ADMA */
    timer_mod(s->transfer_timer,
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SDHC_TRANSFER_DELAY);
}

/* Perform data transfer according to controller configuration */

static void sdhci_data_transfer(void *opaque)
{
    SDHCIState *s = (SDHCIState *)opaque;

    if (s->adma3_pending) {
        s->adma3_pending = false;
        sdhci_adma3_program(s);
        return;
    }
    if (s->trnmod & SDHC_TRNS_DMA) {
        switch (sdhci_get_dma_type(s)) {
        case SDHC_CTRL_SDMA:
            sdhci_sdma_transfer(s);
            break;
        case SDHC_CTRL_ADMA1_32:
            if (!(s->capareg & R_SDHC_CAPAB_ADMA1_MASK)) {
                trace_sdhci_error("ADMA1 not supported");
                break;
            }

            sdhci_do_adma(s);
            break;
        case SDHC_CTRL_ADMA2_32:
            if (!(s->capareg & R_SDHC_CAPAB_ADMA2_MASK)) {
                trace_sdhci_error("ADMA2 not supported");
                break;
            }

            sdhci_do_adma(s);
            break;
        case SDHC_CTRL_ADMA2_64:
            if (!(s->capareg & R_SDHC_CAPAB_ADMA2_MASK) ||
                    !(s->capareg & R_SDHC_CAPAB_BUS64BIT_MASK)) {
                trace_sdhci_error("64 bit ADMA not supported");
                break;
            }

            sdhci_do_adma(s);
            break;
        default:
            trace_sdhci_error("Unsupported DMA type");
            break;
        }
    } else {
        if ((s->trnmod & SDHC_TRNS_READ) && sdbus_data_ready(&s->sdbus)) {
            s->prnsts |= SDHC_DOING_READ | SDHC_DATA_INHIBIT |
                    SDHC_DAT_LINE_ACTIVE;
            sdhci_read_block_from_card(s);
        } else {
            s->prnsts |= SDHC_DOING_WRITE | SDHC_DAT_LINE_ACTIVE |
                    SDHC_SPACE_AVAILABLE | SDHC_DATA_INHIBIT;
            sdhci_write_block_to_card(s);
        }
    }
}

/*
 * TI K3 with "cmd-line-ns": the command written cmd_line_ns ago leaves the
 * CMD line now; Command Inhibit (CMD) goes back to 0 and the command ends
 * (Command Complete, response, data phase) with the argument it was sent
 * with.
 */
static void sdhci_cmd_line_done(void *opaque)
{
    SDHCIState *s = opaque;
    uint32_t arg = s->argument;

    if (!s->cmd_on_line) {
        return;
    }
    s->cmd_on_line = false;
    s->prnsts &= ~SDHC_CMD_INHIBIT;
    s->argument = s->line_arg;
    sdhci_send_command(s);
    s->argument = arg;
}

/*
 * TI K3 with "cmd-line-ns": the Auto CMD12 leaves the CMD line; its errors
 * show now. A command without data (CMD_wo_DAT) written while it was on the
 * line waited for it: after an Auto CMD12 error (AUTOCMD_ERR_STS 4:1) it is
 * not issued, CMD_NOT_ISSUED is set and holds Command Inhibit (CMD)
 * (sdhci_ti_cmd_held) until Software Reset For CMD Line; else it goes on
 * the line now (sheets 159/160 AUTOCMD_ERR_STS[7]; TRM 12.3.6.4.1.10.2,
 * case D: CMD_wo_DAT not issued, an error in the memory transfer).
 * HW-VERIFY(mmc-acmd): a command with data written then is not held back
 * here; TI: Command Inhibit (DAT) during the Auto CMD12 is not described;
 * check: on the EVM, a CMD18 with Auto CMD12 and a CMD13 written just after
 * the last block, CMD_NOT_ISSUED read after a forced Auto CMD12 timeout
 * (pull CMD) -- not reproducible from U-Boot without a fault.
 */
static void sdhci_acmd_line_done(void *opaque)
{
    SDHCIState *s = opaque;

    if (!s->acmd_on_line) {
        return;
    }
    s->acmd_on_line = false;
    sdhci_acmd_report(s, s->acmd_line_err);
    if (s->cmd_waiting) {
        s->cmd_waiting = false;
        if (s->acmd_line_err) {
            s->acmd12errsts |= TI_K3_ACMD_CMD_NOT_ISS;
            s->prnsts &= ~SDHC_CMD_INHIBIT;
            qemu_log_mask(LOG_GUEST_ERROR, "sdhci: CMD%u not issued after "
                          "an Auto CMD12 error\n", s->cmdreg >> 8);
        } else {
            s->cmd_on_line = true;
            timer_mod(s->cmd_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      s->cmd_line_ns);
        }
    }
    s->acmd_line_err = 0;
    sdhci_update_irq(s);
}

static bool sdhci_can_issue_command(SDHCIState *s)
{
    if (!SDHC_CLOCK_IS_ON(s->clkcon) ||
        (((s->prnsts & SDHC_DATA_INHIBIT) || s->stopped_state) &&
        ((s->cmdreg & SDHC_CMD_DATA_PRESENT) ||
        ((s->cmdreg & SDHC_CMD_RESPONSE) == SDHC_CMD_RSP_WITH_BUSY &&
        !(SDHC_COMMAND_TYPE(s->cmdreg) == SDHC_CMD_ABORT))))) {
        return false;
    }

    return true;
}

/*
 * The Buffer Data Port register must be accessed in sequential and
 * continuous manner
 */
static inline bool
sdhci_buff_access_is_sequential(SDHCIState *s, unsigned byte_num)
{
    if ((s->data_count & 0x3) != byte_num) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "SDHCI: Non-sequential access to Buffer Data Port"
                      " register is prohibited\n");
        return false;
    }
    return true;
}

static void sdhci_resume_pending_transfer(SDHCIState *s)
{
    timer_del(s->transfer_timer);
    sdhci_data_transfer(s);
}

/*
 * TI K3 MMCSD (property "ti-k3"; J784S4 TRM SPRUJ52E 12.3.6, register
 * workbook sheets 160/161 mmc_ctlcfg and mmc_sscfg)
 *
 * - Capabilities and Maximum Current are the subsystem's CTL_CFG_2-5,
 *   Preset Value 0-8 its CTL_CFG_6-14 (12:0 of each; TI's Preset Value
 *   0-7 at 0x60-0x6e, 8 at 0x72; 0x70 and Preset Value 10 at 0x74 read 0): ti-k3-sdhci-phy pushes them (sdhci_set_capabilities,
 *   sdhci_set_preset) at reset and on every CTL_CFG write.
 * - Preset Value Enable (Host Control 2 bit 15): SDCLK Frequency Select,
 *   Clock Generator Select (Clock Control 15:5) and Driver Strength Select
 *   (Host Control 2 5:4) are set from the preset of the current mode: 3.3 V
 *   signalling: High Speed Enable selects High Speed (0x64), else Default
 *   Speed (0x62); 1.8 V: UHS Mode Select 0-4 SDR12-DDR50 (0x66-0x6e), 5
 *   HS400 (0x72, TI's Preset Value 8). The Initialization preset (0x60) is
 *   never selected: when the host would select it is not in TI's text.
 * - Block Gap Control keeps BOOT_ACK_ENA (reset 1), ALT_BOOT_MODE,
 *   BOOT_ENABLE, SPI_MODE, INTRPT_AT_BLK_GAP and RDWAIT_CTRL as written;
 *   the boot operation itself is not modelled.
 * - Stop At Block Gap on a read is accepted at the gap whatever
 *   RDWAIT_CTRL: with 1 the host holds the card by Read Wait, with 0 it
 *   stops the SD clock; both look the same to software.
 *   HW-VERIFY(mmcsd-read-wait): a read stop is taken at the gap with
 *   RDWAIT_CTRL 0 too; TI: the stop is accepted when read wait can be
 *   asserted and RDWAIT_CTRL is 1, and "if Read Wait is not supported, Host
 *   Controller stops SD Clock at the block gap" (12.3.6.4.1.12.3); check: a
 *   multi-block eMMC read with STOP_AT_BLK_GAP 1, RDWAIT_CTRL 0, look for
 *   Block Gap Event and DATA_LINE_ACTIVE 0 at the gap.
 * - ADMA_ERR_STATUS (0x54) is read-only as the sheets give it: a write,
 *   1 to ADMA_ERR_STATE too, leaves it, so the state and ADMA_LENGTH_ERR
 *   stay readable after ADMA Error is cleared in ERROR_INTR_STS; Software
 *   Reset For All clears it.
 *   HW-VERIFY(mmcsd-adma-err): ADMA_ERR_STATUS ignores writes; TI: the
 *   sheets give ADMA_ERR_STATE and ADMA_LENGTH_ERR access R, yet
 *   12.3.6.4.1.7.2.3 step 14 writes 1 to ADMA_ERR_STATE "to clear this
 *   bit" and step 15 reads the register afterwards for the cause; check:
 *   an ADMA2 read whose End descriptor comes before the block count, then
 *   write 03h to 54h and read it back.
 * - BOOT_TIMEOUT_CONTROL (0xf4) is stored. VENDOR_REGISTER (0xf8, reset
 *   4E20h): EMMC_HW_RESET 1 drives the eMMC's RST_n low (sdbus_hw_reset on
 *   its rising edge); AUTOGATE_SDCLK, CMD11_PD_TIMER and ENHANCED_STROBE
 *   are stored (no SDCLK, no power-down timer, no strobe to model).
 * - Host Controller Version: property "hcver" (TI: 1004h, spec 4.10).
 */

/*
 * ADMA3 (TI K3: TRM SPRUJ52E 12.3.6.3.5 "ADMA2 and ADMA3", sheets 159/160
 * ADMA3_DESC_ADDRESS 78h, HOST_CONTROL1 DMA_SELECT 11b in Version 4 mode,
 * CAPABILITIES ADMA3_SUPPORT): a write to the last byte of the Integrated
 * Descriptor Address (7Bh with 32-bit, 7Fh with 64-bit addressing) starts
 * it. The ADMA3 fetches one integrated descriptor (a pointer to a command
 * descriptor, 8 bytes with 32-bit and 16 bytes with 64-bit addressing),
 * increments the register, loads the command descriptor's four register
 * values (32-bit Block Count, Block Size and 16-bit Block Count, Argument,
 * Transfer Mode and Command), runs that command with the ADMA2 descriptors
 * that follow it, and goes on to the next integrated descriptor until one
 * with End. Command Complete and Transfer Complete of the programs before
 * the last are not reported; an error stops the ADMA3 at the program.
 * HW-VERIFY(mmc): the ADMA3 descriptor formats: integrated descriptor
 * attribute bits Valid 0, End 1, Act 5:3 = 111b with the command
 * descriptor's address in bits 63:32 (127:64 with 64-bit addressing);
 * command descriptor four 8-byte lines, attribute Valid, Act 5:3 = 001b
 * (End on the fourth), register value in bits 63:32, lines in the order of
 * registers 00h, 04h, 08h, 0Ch, the ADMA2 descriptors directly after; only
 * the last program's Transfer Complete is reported; TI: TRM 12.3.6.3.5
 * and sheets 159/160 give the start (write to 7Bh/7Fh), the address
 * increment and DMA_SELECT 11b only and refer to the SD Host Controller
 * specification 4.10, which we do not hold: the formats are that
 * specification's as remembered; no TI driver uses ADMA3; check: U-Boot
 * on the EVM: build one integrated descriptor and command descriptor for
 * a CMD17 in memory (as tests/qtest/j784s4-mmc-behav-test.c adma3 does),
 * `mw.w 0x04f8003e 0x1000; mw.b 0x04f80028 0x18; mw.l 0x04f80078 <addr>`
 * and read the block's data and Normal Interrupt Status 0x04f80030
 */
#define SDHC_ADMA3_ACT_MASK     0x38
#define SDHC_ADMA3_ACT_CMD      0x08    /* command descriptor line (SD) */
#define SDHC_ADMA3_ACT_INTEG    0x38    /* integrated descriptor */

static void sdhci_adma3_error(SDHCIState *s)
{
    s->adma3_active = false;
    s->adma3_pending = false;
    s->admaerr &= ~SDHC_ADMAERR_STATE_MASK;
    s->admaerr |= SDHC_ADMAERR_STATE_ST_FDS;
    sdhci_set_error(s, SDHC_EIS_ADMAERR);
    sdhci_update_irq(s);
}

static void sdhci_adma3_program(SDHCIState *s)
{
    bool a64 = sdhci_64bit_addressing_enabled(s);
    MemTxAttrs attrs = sdhci_dma_attrs(s, false, false);
    hwaddr integ = s->adma3_addr & (a64 ? ~7ULL : 0xfffffffcULL);
    uint8_t d[16] = {};
    uint8_t c[32] = {};
    uint32_t v[4];
    hwaddr cmd;

    if (!s->adma3_active) {
        return;
    }
    if (dma_memory_read(s->dma_as, integ, d, a64 ? 16 : 8, attrs) ||
        !(d[0] & SDHC_ADMA_ATTR_VALID)) {
        trace_sdhci_error("ADMA3: invalid integrated descriptor");
        sdhci_adma3_error(s);
        return;
    }
    s->adma3_addr = integ + (a64 ? 16 : 8);
    s->adma3_last = d[0] & SDHC_ADMA_ATTR_END;
    if ((d[0] & SDHC_ADMA3_ACT_MASK) != SDHC_ADMA3_ACT_INTEG) {
        /* no pointer: nothing to run for this entry */
        if (s->adma3_last) {
            s->adma3_active = false;
            if (s->norintstsen & SDHC_NISEN_TRSCMP) {
                s->norintsts |= SDHC_NIS_TRSCMP;
            }
            sdhci_update_irq(s);
        } else {
            sdhci_adma3_next(s);
        }
        return;
    }
    cmd = a64 ? ldq_le_p(d + 8) : (uint32_t)ldl_le_p(d + 4);
    if (dma_memory_read(s->dma_as, cmd, c, sizeof(c), attrs)) {
        trace_sdhci_error("ADMA3: command descriptor not readable");
        sdhci_adma3_error(s);
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (!(c[8 * i] & SDHC_ADMA_ATTR_VALID) ||
            (c[8 * i] & SDHC_ADMA3_ACT_MASK) != SDHC_ADMA3_ACT_CMD) {
            trace_sdhci_error("ADMA3: invalid command descriptor");
            sdhci_adma3_error(s);
            return;
        }
        v[i] = ldl_le_p(c + 8 * i + 4);
    }
    /* the 32-bit Block Count serves when the 16-bit one is 0 */
    s->sdmasysad = v[0];
    s->blksize = v[1] & 0x7fff;
    if (extract32(s->blksize, 0, 12) > s->buf_maxsz) {
        s->blksize = deposit32(s->blksize, 0, 12, s->buf_maxsz);
    }
    s->blkcnt = (v[1] >> 16) ? v[1] >> 16 : v[0];
    if (!(v[1] >> 16) && v[0] > 0xffff) {
        qemu_log_mask(LOG_UNIMP, "sdhci: ADMA3 32-bit block count %u above "
                      "65535 is not modelled\n", v[0]);
    }
    s->argument = v[2];
    s->trnmod = v[3] & TI_K3_TRNMOD_MASK;
    s->cmdreg = v[3] >> 16;
    s->admasysaddr = cmd + 32;
    s->data_count = 0;
    if (!SDHC_CLOCK_IS_ON(s->clkcon)) {
        trace_sdhci_error("ADMA3: SD clock off");
        sdhci_adma3_error(s);
        return;
    }
    sdhci_send_command(s);
    if (s->errintsts & ~s->adma3_err0) {
        s->adma3_active = false;
        return;
    }
    if (!TRANSFERRING_DATA(s->prnsts) && !timer_pending(s->transfer_timer) &&
        s->adma3_active) {
        /* no data phase (or it ended inside the command): go on */
        sdhci_adma3_next(s);
    }
}

/* a program ended: the next one in the next tick, or the end */
static void sdhci_adma3_next(SDHCIState *s)
{
    if (!s->adma3_active) {
        return;
    }
    if (s->errintsts & ~s->adma3_err0) {
        s->adma3_active = false;
        return;
    }
    if (s->adma3_last) {
        s->adma3_active = false;
        s->adma3_last = false;
        return;
    }
    /* not the last program: its completion is not reported */
    s->norintsts &= ~(SDHC_NIS_CMDCMP | SDHC_NIS_TRSCMP);
    sdhci_update_irq(s);
    s->adma3_pending = true;
    timer_mod(s->transfer_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SDHC_TRANSFER_DELAY);
}

static void sdhci_adma3_start(SDHCIState *s)
{
    if (!sdhci_version4_enabled(s) ||
        SDHC_DMA_TYPE(s->hostctl1) != SDHC_CTRL_ADMA2_64 ||
        !FIELD_EX64(s->capareg, SDHC_CAPAB, ADMA3) ||
        TRANSFERRING_DATA(s->prnsts) || s->adma3_active) {
        return;
    }
    s->adma3_active = true;
    s->adma3_last = false;
    s->adma3_pending = false;
    /* errors set before the start (R/W1TC, left by software) */
    s->adma3_err0 = s->errintsts;
    sdhci_adma3_program(s);
}

#include "sdhci-cqe.c.inc"

/* HW-VERIFY(mmc): with Preset Value Enable (Host Control 2 bit 15) the MMCSD host never selects the Initialization preset (0x60): at 3.3 V signalling it loads the Default Speed (0x62) or High Speed (0x64) preset, at 1.8 V the preset of UHS Mode Select; TI: silent on when the host selects the Initialization preset (TRM SPRUJ52E 12.3.6 and workbook sheets 160/161 list Preset Value 0-8 only); check: U-Boot prompt on the EVM, MMCSD0 idle after `mmc dev 0`: `md.w 0x04f80060 3` (Initialization, Default Speed, High Speed presets), set Preset Value Enable with `mw.w 0x04f8003e 0x8000`, then `md.w 0x04f8002c 1` (Clock Control): the model is right if the SDCLK Frequency Select bits match the Default Speed or High Speed preset and not the Initialization one (restore with `mw.w 0x04f8003e 0` and `mmc rescan`) */
static int sdhci_ti_preset_index(SDHCIState *s)
{
    static const int8_t uhs[8] = { 3, 4, 5, 6, 7, 9, -1, -1 };

    if (!FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, V18_ENA)) {
        return (s->hostctl1 & SDHC_CTRL_HIGH_SPEED) ? 2 : 1;
    }
    return uhs[FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, UHS_MODE_SEL)];
}

static void sdhci_ti_apply_preset(SDHCIState *s)
{
    int i;
    uint16_t p;

    if (!s->ti_k3 || !FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, PRESET_ENA)) {
        return;
    }
    i = sdhci_ti_preset_index(s);
    if (i < 0) {
        return;
    }
    p = s->preset[i];
    s->clkcon = (s->clkcon & 0x001f) | ((p & 0xff) << 8) |
                (((p >> 8) & 3) << 6) | (((p >> 10) & 1) << 5);
    s->hostctl2 = FIELD_DP32(s->hostctl2, SDHC_HOSTCTL2, DRIVER_STRENGTH,
                             p >> 14);
}

void sdhci_set_capabilities(SDHCIState *s, uint64_t caps, uint64_t maxcurr)
{
    s->capareg = caps;
    s->maxcurr = maxcurr;
}

void sdhci_set_preset(SDHCIState *s, unsigned idx, uint16_t val)
{
    /* TI's Preset Value 0-7 at 0x60-0x6e, 8 (HS400) at 0x72; 0x70 reads 0 */
    assert(idx <= 8);
    s->preset[idx < 8 ? idx : 9] = val & TI_K3_PRESET_MASK;
    sdhci_ti_apply_preset(s);
}

uint64_t sdhci_sdclk_hz(SDHCIState *s)
{
    uint64_t base = FIELD_EX64(s->capareg, SDHC_CAPAB, BASECLKFREQ) * 1000000ULL;
    unsigned mult = FIELD_EX64(s->capareg, SDHC_CAPAB, CLOCK_MULT);
    unsigned n = ((s->clkcon >> 8) & 0xff) | (((s->clkcon >> 6) & 3) << 8);

    if (!(s->clkcon & SDHC_CLOCK_SDCLK_EN) ||
        !(s->clkcon & SDHC_CLOCK_INT_EN)) {
        return 0;
    }
    if ((s->clkcon & (1 << 5)) && mult) {
        return base * (mult + 1) / (n + 1);     /* programmable clock mode */
    }
    return n ? base / (2 * n) : base;           /* divided clock mode */
}

/*
 * TI K3 (Version 4.10): Command Inhibit (CMD) "keeps indicating 1 while
 * any of response error statuses is set to 1, Command Not Issued by Error
 * in this register is set to 1 or Command Not Issued by Auto CMD12 Error
 * in the Auto CMD Error Status register is set to 1. Software Reset For
 * CMD Line is used to clear the error statuses above and this status"
 * (sheets 159/160 PRESENTSTATE[0]). The response error statuses are
 * ERROR_INTR_STS 3:0 and Response Error (11), the ones SWRST_FOR_CMD
 * clears (sdhci_reset_write).
 */
static bool sdhci_ti_cmd_held(SDHCIState *s)
{
    return s->ti_k3 &&
           ((s->errintsts & (SDHC_EIS_CMD_LINE | SDHC_EIS_RESP)) ||
            (s->prnsts & TI_K3_PRNSTS_NOT_ISS) ||
            (s->acmd12errsts & TI_K3_ACMD_CMD_NOT_ISS));
}

bool sdhci_cmd_idle(SDHCIState *s)
{
    return !(s->prnsts & SDHC_CMD_INHIBIT);
}

static bool sdhci_ti_read(SDHCIState *s, hwaddr off, uint32_t *ret)
{
    if (off >= TI_K3_PRESET_BASE && off <= TI_K3_PRESET_LAST) {
        unsigned i = (off - TI_K3_PRESET_BASE) / 2;

        *ret = s->preset[i] | (i + 1 < ARRAY_SIZE(s->preset) ?
                               (uint32_t)s->preset[i + 1] << 16 : 0);
        return true;
    }
    switch (off) {
    case TI_K3_ADMA3_ADDR:
        *ret = (uint32_t)s->adma3_addr;
        return true;
    case TI_K3_ADMA3_ADDR + 4:
        *ret = (uint32_t)(s->adma3_addr >> 32);
        return true;
    case TI_K3_BOOT_TIMEOUT:
        *ret = s->boot_timeout;
        return true;
    case TI_K3_VENDOR:
        *ret = s->ti_vendor;
        return true;
    }
    return false;
}

static bool sdhci_ti_write(SDHCIState *s, hwaddr off, uint32_t mask,
                           uint32_t value)
{
    if (off >= TI_K3_PRESET_BASE && off <= TI_K3_PRESET_LAST) {
        qemu_log_mask(LOG_GUEST_ERROR, "SDHC wr @0x%02" HWADDR_PRIx
                      ": Preset Value registers are read-only\n", off);
        return true;
    }
    switch (off) {
    case TI_K3_ADMA3_ADDR:
        s->adma3_addr = (s->adma3_addr & (0xffffffff00000000ULL | mask)) |
                        value;
        if (!(mask & 0xff000000) && !sdhci_64bit_addressing_enabled(s)) {
            sdhci_adma3_start(s);
        }
        return true;
    case TI_K3_ADMA3_ADDR + 4:
        s->adma3_addr = (s->adma3_addr & (0x00000000ffffffffULL |
                         ((uint64_t)mask << 32))) | ((uint64_t)value << 32);
        if (!(mask & 0xff000000) && sdhci_64bit_addressing_enabled(s)) {
            sdhci_adma3_start(s);
        }
        return true;
    case TI_K3_BOOT_TIMEOUT:
        MASKED_WRITE(s->boot_timeout, mask, value);
        return true;
    case TI_K3_VENDOR: {
        uint32_t old = s->ti_vendor;

        MASKED_WRITE(s->ti_vendor, mask, value & TI_K3_VENDOR_MASK);
        s->ti_vendor &= TI_K3_VENDOR_MASK;
        if ((s->ti_vendor & ~old) & TI_K3_VENDOR_EMMC_HW_RESET) {
            sdbus_hw_reset(&s->sdbus);
        }
        return true;
    }
    }
    return false;
}

static uint64_t sdhci_read(void *opaque, hwaddr offset, unsigned size)
{
    SDHCIState *s = (SDHCIState *)opaque;
    uint32_t ret = 0;

    if (timer_pending(s->transfer_timer) && !s->adma3_pending) {
        sdhci_resume_pending_transfer(s);
    }

    switch (offset & ~0x3) {
    case SDHC_SYSAD:
        ret = s->sdmasysad;
        break;
    case SDHC_BLKSIZE:
        ret = s->blksize | (s->blkcnt << 16);
        break;
    case SDHC_ARGUMENT:
        ret = s->argument;
        break;
    case SDHC_TRNMOD:
        ret = s->trnmod | (s->cmdreg << 16);
        break;
    case SDHC_RSPREG0 ... SDHC_RSPREG3:
        ret = s->rspreg[((offset & ~0x3) - SDHC_RSPREG0) >> 2];
        break;
    case  SDHC_BDATA:
        if (sdhci_buff_access_is_sequential(s, offset - SDHC_BDATA)) {
            ret = sdhci_read_dataport(s, size);
            trace_sdhci_access("rd", size << 3, offset, "->", ret, ret);
            return ret;
        }
        break;
    case SDHC_PRNSTS:
        ret = s->prnsts;
        if (sdhci_ti_cmd_held(s)) {
            ret |= SDHC_CMD_INHIBIT;
        }
        ret = FIELD_DP32(ret, SDHC_PRNSTS, DAT_LVL,
                         sdbus_get_dat_lines(&s->sdbus));
        ret = FIELD_DP32(ret, SDHC_PRNSTS, CMD_LVL,
                         sdbus_get_cmd_line(&s->sdbus));
        break;
    case SDHC_HOSTCTL:
        ret = s->hostctl1 | (s->pwrcon << 8) | (s->blkgap << 16) |
              (s->wakcon << 24);
        break;
    case SDHC_CLKCON:
        ret = s->clkcon | (s->timeoutcon << 16);
        break;
    case SDHC_NORINTSTS:
        ret = s->norintsts | (s->errintsts << 16);
        break;
    case SDHC_NORINTSTSEN:
        ret = s->norintstsen | (s->errintstsen << 16);
        break;
    case SDHC_NORINTSIGEN:
        ret = s->norintsigen | (s->errintsigen << 16);
        break;
    case SDHC_ACMD12ERRSTS:
        ret = s->acmd12errsts | (s->hostctl2 << 16);
        break;
    case SDHC_CAPAB:
        ret = (uint32_t)s->capareg;
        break;
    case SDHC_CAPAB + 4:
        ret = (uint32_t)(s->capareg >> 32);
        break;
    case SDHC_MAXCURR:
        ret = (uint32_t)s->maxcurr;
        break;
    case SDHC_MAXCURR + 4:
        ret = (uint32_t)(s->maxcurr >> 32);
        break;
    case SDHC_ADMAERR:
        ret =  s->admaerr;
        break;
    case SDHC_ADMASYSADDR:
        ret = (uint32_t)s->admasysaddr;
        break;
    case SDHC_ADMASYSADDR + 4:
        ret = (uint32_t)(s->admasysaddr >> 32);
        break;
    case SDHC_SLOT_INT_STATUS:
        ret = (s->version << 16) | sdhci_slotint(s);
        break;
    default:
        if (s->ti_k3 && sdhci_ti_read(s, offset & ~0x3, &ret)) {
            break;
        }
        qemu_log_mask(LOG_UNIMP, "SDHC rd_%ub @0x%02" HWADDR_PRIx " "
                      "not implemented\n", size, offset);
        break;
    }

    ret >>= (offset & 0x3) * 8;
    ret &= (1ULL << (size * 8)) - 1;
    trace_sdhci_access("rd", size << 3, offset, "->", ret, ret);
    return ret;
}

static inline void sdhci_blkgap_write(SDHCIState *s, uint8_t value)
{
    if ((value & SDHC_STOP_AT_GAP_REQ) && (s->blkgap & SDHC_STOP_AT_GAP_REQ)) {
        return;
    }
    s->blkgap = value & (s->ti_k3 ? TI_K3_BLKGAP_STORED : SDHC_STOP_AT_GAP_REQ);

    if ((value & SDHC_CONTINUE_REQ) && s->stopped_state &&
            (s->blkgap & SDHC_STOP_AT_GAP_REQ) == 0) {
        uint8_t was = s->stopped_state;
        bool paused = s->gap_paused;

        /*
         * Continue Request restarts the transfer that rests at the gap
         * and clears itself (TRM SPRUJ52E 12.3.6.4.1.12.3; sheets 159/160
         * BLOCK_GAP_CONTROL[1])
         */
        s->stopped_state = sdhc_not_stopped;
        s->gap_paused = false;
        if (!paused) {
            /* the stop had not taken effect yet: just carry on */
            if (TRANSFERRING_DATA(s->prnsts) && s->blkcnt != 1) {
                s->prnsts |= SDHC_DAT_LINE_ACTIVE;
            }
        } else if (was == sdhc_gap_read) {
            s->prnsts |= SDHC_DAT_LINE_ACTIVE | SDHC_DOING_READ |
                         SDHC_DATA_INHIBIT;
            sdhci_read_block_from_card(s);
        } else {
            s->prnsts |= SDHC_DAT_LINE_ACTIVE | SDHC_DOING_WRITE |
                         SDHC_DATA_INHIBIT | SDHC_SPACE_AVAILABLE;
            if (s->norintstsen & SDHC_NISEN_WBUFRDY) {
                s->norintsts |= SDHC_NIS_WBUFRDY;
            }
            sdhci_update_irq(s);
        }
    } else if (!s->stopped_state && (value & SDHC_STOP_AT_GAP_REQ)) {
        if (s->prnsts & SDHC_DOING_READ) {
            s->stopped_state = sdhc_gap_read;
        } else if (s->prnsts & SDHC_DOING_WRITE) {
            s->stopped_state = sdhc_gap_write;
        }
    }
}

static inline void sdhci_reset_write(SDHCIState *s, uint8_t value)
{
    /*
     * The three bits act on their own: a driver sets Software Reset For
     * CMD Line and For DAT Line in one write after an error (Linux
     * sdhci_reset_for(host, REQUEST_ERROR); TI J784S4 TRM 12.3.6.4.1.10.1)
     */
    if (value & SDHC_RESET_ALL) {
        sdhci_reset(s);
        return;
    }
    if (value & SDHC_RESET_CMD) {
        /* a command on the CMD line ("cmd-line-ns") is abandoned */
        timer_del(s->cmd_timer);
        s->cmd_on_line = false;
        s->cmd_waiting = false;     /* one waiting for the Auto CMD12 too */
        s->prnsts &= ~(SDHC_CMD_INHIBIT | TI_K3_PRNSTS_NOT_ISS);
        s->norintsts &= ~SDHC_NIS_CMDCMP;
        if (s->ti_k3) {
            /*
             * From Version 4.10 Software Reset For CMD Line also clears
             * the response error statuses of Command Inhibit (CMD)
             * (sheets 159/160 SOFTWARE_RESET[1]).
             * HW-VERIFY(mmc): the bits cleared are Command Timeout, CRC,
             * End Bit and Index Error (ERROR_INTR_STS 3:0) and Response
             * Error (11); Auto CMD, data, ADMA, tuning and host errors
             * stay; TI: SOFTWARE_RESET SWRST_FOR_CMD lists, from Version
             * 4.10, the Error Interrupt Status bits for responses to
             * Command Inhibit (CMD) commands without naming the bits;
             * check: U-Boot
             * prompt on the EVM: `mw.w 0x04f80052 0x0b1f` (FORCE_EVNT_
             * ERR_INT_STS), `md.w 0x04f80032 1` reads 0b1f, `mw.b
             * 0x04f8002f 2`, `md.w 0x04f80032 1`: the model is right if it
             * reads 0310 (clear with `mw.w 0x04f80032 0xffff`)
             */
            s->errintsts &= ~(SDHC_EIS_CMD_LINE | SDHC_EIS_RESP);
            /*
             * and the other statuses that hold Command Inhibit (CMD):
             * CMD_NOT_ISS_BY_ERR above and AUTOCMD_ERR_STS CMD_NOT_ISSUED
             * (sheets 159/160 PRESENTSTATE[0] "Software Reset For CMD
             * Line is used to clear the error statuses above and this
             * status"; sdhci_ti_cmd_held)
             */
            s->acmd12errsts &= ~TI_K3_ACMD_CMD_NOT_ISS;
            if (!s->errintsts) {
                s->norintsts &= ~SDHC_NIS_ERR;
            }
            sdhci_update_irq(s);
        }
    }
    if (value & SDHC_RESET_DATA) {
        timer_del(s->transfer_timer);
        timer_del(s->data_timeout_timer);
        s->data_count = 0;
        s->prnsts &= ~(SDHC_SPACE_AVAILABLE | SDHC_DATA_AVAILABLE |
                SDHC_DOING_READ | SDHC_DOING_WRITE |
                SDHC_DATA_INHIBIT | SDHC_DAT_LINE_ACTIVE);
        s->blkgap &= ~(SDHC_STOP_AT_GAP_REQ | SDHC_CONTINUE_REQ);
        s->stopped_state = sdhc_not_stopped;
        s->sdma_boundary_paused = false;
        s->gap_paused = false;
        s->adma3_active = false;
        s->adma3_pending = false;
        s->inject_now = 0;
        s->norintsts &= ~(SDHC_NIS_WBUFRDY | SDHC_NIS_RBUFRDY |
                SDHC_NIS_DMA | SDHC_NIS_TRSCMP | SDHC_NIS_BLKGAP);
    }
}

static void
sdhci_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    SDHCIState *s = (SDHCIState *)opaque;
    unsigned shift =  8 * (offset & 0x3);
    uint32_t mask = ~(((1ULL << (size * 8)) - 1) << shift);
    uint32_t value = val;
    uint8_t old_pwrcon = s->pwrcon;
    value <<= shift;

    if (timer_pending(s->transfer_timer) && !s->adma3_pending) {
        sdhci_resume_pending_transfer(s);
    }

    switch (offset & ~0x3) {
    case SDHC_SYSAD:
        if (!TRANSFERRING_DATA(s->prnsts) ||
            (!sdhci_version4_enabled(s) && s->sdma_boundary_paused)) {
            s->sdmasysad = (s->sdmasysad & mask) | value;
            MASKED_WRITE(s->sdmasysad, mask, value);
            /* A completed selected-address write resumes stopped SDMA */
            if (!sdhci_version4_enabled(s) && !(mask & 0xff000000) &&
                s->sdma_boundary_paused &&
                sdhci_sdma_transfer_active(s)) {
                sdhci_resume_sdma_transfer(s);
            }
        }
        break;
    case SDHC_BLKSIZE:
        if (!TRANSFERRING_DATA(s->prnsts)) {
            uint16_t blksize = s->blksize;

            /*
             * [14:12] SDMA Buffer Boundary
             * [11:00] Transfer Block Size
             */
            MASKED_WRITE(s->blksize, mask, extract32(value, 0, 15));
            MASKED_WRITE(s->blkcnt, mask >> 16, value >> 16);

            /* Limit block size to the maximum buffer size */
            if (extract32(s->blksize, 0, 12) > s->buf_maxsz) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: Size 0x%x is larger than "
                              "the maximum buffer 0x%x\n", __func__, s->blksize,
                              s->buf_maxsz);

                s->blksize = deposit32(s->blksize, 0, 12, s->buf_maxsz);
            }

            /*
             * If the block size is programmed to a different value from
             * the previous one, reset the data pointer of s->fifo_buffer[]
             * so that s->fifo_buffer[] can be filled in using the new block
             * size in the next transfer.
             */
            if (blksize != s->blksize) {
                s->data_count = 0;
            }
        }

        break;
    case SDHC_ARGUMENT:
        MASKED_WRITE(s->argument, mask, value);
        break;
    case SDHC_TRNMOD:
        /*
         * DMA can be enabled only if it is supported as indicated by
         * capabilities register
         */
        if (!(s->capareg & R_SDHC_CAPAB_SDMA_MASK)) {
            value &= ~SDHC_TRNS_DMA;
        }

        /*
         * TI K3: a command is on the CMD line ("cmd-line-ns"), Command
         * Inhibit (CMD) 1: software writes no new command then (TRM
         * 12.3.6.4.1.7.1.1, sheets 159/160 PRESENTSTATE[0]).
         * HW-VERIFY(mmc): a TRANSFER_MODE/COMMAND write while Command
         * Inhibit (CMD) is 1 for a command on the line is ignored and the
         * command on the line ends as sent; TI: says only that software
         * must not write one then; check: U-Boot prompt on the EVM, MMCSD0
         * idle after `mmc dev 0`, SD clock lowered to 400 kHz: `mw.l
         * 0x04f80008 0x10000; mw.l 0x04f8000c 0x0d1a0000; mw.l 0x04f8000c
         * 0x07000000; md.l 0x04f80010 1`: the model is right if the
         * response is CMD13's card status (state tran) and `mmc read`
         * still works (the card was not deselected)
         */
        if (s->cmd_on_line || s->cmd_waiting) {
            qemu_log_mask(LOG_GUEST_ERROR, "sdhci: TRANSFER_MODE/COMMAND "
                          "written while a command is on the CMD line: "
                          "ignored\n");
            break;
        }

        /* TRNMOD writes are inhibited while Command Inhibit (DAT) is true */
        if (s->prnsts & SDHC_DATA_INHIBIT) {
            mask |= 0xffff;
        }

        MASKED_WRITE(s->trnmod, mask, value &
                     (s->ti_k3 ? TI_K3_TRNMOD_MASK :
                      s->sd_spec_version >= 3 ? SDHC_TRNMOD_V3_MASK
                                              : SDHC_TRNMOD_MASK));
        MASKED_WRITE(s->cmdreg, mask >> 16, value >> 16);

        /* Writing to the upper byte of CMDREG triggers SD command generation */
        if ((mask & 0xFF000000) || !sdhci_can_issue_command(s)) {
            break;
        }
        if (sdhci_cq_owns_bus(s)) {
            /* the CQE has the bus until software halts it */
            qemu_log_mask(LOG_GUEST_ERROR, "sdhci: command written while "
                          "the command queueing engine runs (not halted)\n");
            break;
        }
        if (sdhci_ti_cmd_held(s)) {
            /*
             * TI K3: a command written while Command Inhibit (CMD) is
             * held by an error is not issued: PRESENTSTATE
             * CMD_NOT_ISS_BY_ERR "is set to 1 when Host Controller cannot
             * issue a command after setting Command register"; Command
             * Inhibit (CMD) "shall remain 1 and the Command Complete is
             * not set" (sheets 159/160 PRESENTSTATE[27], [0]; TRM
             * 12.3.6.4.1.10 row M158). SWRST_FOR_CMD clears it.
             * HW-VERIFY(mmc): the command is dropped, not issued later
             * once the error status is cleared, and a write-1-to-clear of
             * the response error alone leaves CMD_NOT_ISS_BY_ERR and
             * Command Inhibit (CMD) at 1; TI: PRESENTSTATE[27] names only
             * the setting and SWRST_FOR_CMD as its clear; check: U-Boot
             * prompt on the EVM, MMCSD0 idle after `mmc dev 0`:
             * `mw.w 0x04f80052 1` (forced Command Timeout), `mw.l
             * 0x04f80008 0x10000`, `mw.l 0x04f8000c 0x0d1a0000` (CMD13),
             * `md.l 0x04f80024 1` reads bits 27 and 0 set and `md.w
             * 0x04f80030 1` bit 0 clear; `mw.w 0x04f80032 1` then `md.l
             * 0x04f80024 1` still bits 27 and 0; `mw.b 0x04f8002f 2`
             * clears both
             */
            s->prnsts |= TI_K3_PRNSTS_NOT_ISS;
            qemu_log_mask(LOG_GUEST_ERROR, "sdhci: CMD%u written while "
                          "Command Inhibit (CMD) is held by an error: not "
                          "issued\n", s->cmdreg >> 8);
            break;
        }

        if (s->acmd_on_line && !(s->cmdreg & SDHC_CMD_DATA_PRESENT)) {
            /* a CMD_wo_DAT waits for the Auto CMD12 on the line */
            s->cmd_waiting = true;
            s->line_arg = s->argument;
            s->prnsts |= SDHC_CMD_INHIBIT;
            break;
        }
        if (s->ti_k3 && s->cmd_line_ns) {
            /* the command takes cmd_line_ns on the CMD line */
            s->cmd_on_line = true;
            s->line_arg = s->argument;
            s->prnsts |= SDHC_CMD_INHIBIT;
            timer_mod(s->cmd_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      s->cmd_line_ns);
            break;
        }
        sdhci_send_command(s);
        break;
    case  SDHC_BDATA:
        if (sdhci_buff_access_is_sequential(s, offset - SDHC_BDATA)) {
            sdhci_write_dataport(s, value >> shift, size);
        }
        break;
    case SDHC_HOSTCTL:
        if (!(mask & 0xFF0000)) {
            sdhci_blkgap_write(s, value >> 16);
        }
        MASKED_WRITE(s->hostctl1, mask, value);
        /*
         * TI K3: SD Bus Power has no pin: the card's supply comes from
         * the board's regulators, not from the host, so clearing it does
         * not power-cycle the card; the driver's CMD0 after power-up
         * re-initializes it (TRM 12.3.6.4.1.3 is the generic SD Host
         * flow).
         * HW-VERIFY(mmc): clearing SD_BUS_POWER (Power Control 0x04F80029
         * bit 0) leaves the eMMC on MMCSD0 powered and in its state; TI:
         * TRM 12.3.6.4.1.3 'The card requires voltage rising from 0 volt
         * to detect it correctly', but the data manual's MMC0/MMC1 signal
         * lists (TDA4VP-Q1 5.3.27.1) have no bus power output; check:
         * U-Boot prompt on the EVM after `mmc dev 0`: `mw.b 0x04f80029
         * 0x0a; mw.b 0x04f80029 0x0b`, then `mmc read 0x90000000 0 1`
         * without `mmc rescan`: the model is right if the read works
         * (the card kept its RCA and Transfer state)
         */
        MASKED_WRITE(s->pwrcon, mask >> 8, value >> 8);
        MASKED_WRITE(s->wakcon, mask >> 24, value >> 24);
        if (s->ti_k3) {
            s->wakcon &= 0x07;      /* 7:3 reserved (sheets 159/160) */
        }
        sdhci_update_cd_test(s);
        /* HW-VERIFY(mmc): MMCSD0 (embedded slot: SS CTL_CFG_2 SLOTTYPE 1, no SDCD# pin) lets SD Bus Power (Power Control 0x04F80029 bit 0) be set whatever its card detect state says; TI: register workbook sheets 159/160 POWER_CONTROL SD_BUS_POWER: the controller clears the bit when it sees no card, and PRESENTSTATE CARD_DETECT is the inverse of SDCD#; MMCSD0 has no SDCD# pin (the TRM's pin list has MMC1_SDCD only; SS CTL_CFG_2 SLOTTYPE resets to 1, embedded) and the level its card detect input sees is not given; check: U-Boot prompt on the EVM: `md.l 0x04f80024 1` (Present State: note bits 18:16, card inserted, card state stable, card detect level) and `md.b 0x04f80029 1` after `mmc dev 0`: the model is right if bus power reads set (bit 0) whether or not bit 16 says a card is inserted */
        if ((!(s->prnsts & SDHC_CARD_PRESENT) && !s->power_without_card) ||
                ((s->pwrcon >> 1) & 0x7) < 5 ||
                !(s->capareg & (1 << (31 - ((s->pwrcon >> 1) & 0x7))))) {
            s->pwrcon &= ~SDHC_POWER_ON;
        }
        if ((old_pwrcon & ~s->pwrcon) & SDHC_POWER_ON) {
            sdhci_bus_power_off(s);
        }
        break;
    case SDHC_CLKCON:
        if (!(mask & 0xFF000000)) {
            sdhci_reset_write(s, value >> 24);
        }
        MASKED_WRITE(s->clkcon, mask, value);
        MASKED_WRITE(s->timeoutcon, mask >> 16, value >> 16);
        if (s->ti_k3) {
            s->timeoutcon &= 0x0f;  /* 7:4 reserved (sheets 159/160) */
            /*
             * CLKGEN_SEL (bit 5) is R/W only with Programmable Clock Mode,
             * a non-zero CAPABILITIES Clock Multiplier; else read-only 0
             * (sheets 159/160 CLOCK_CONTROL[5], TRM 12.3.6.4.1.2.1)
             */
            if (!FIELD_EX64(s->capareg, SDHC_CAPAB, CLOCK_MULT)) {
                s->clkcon &= ~(1u << 5);
            }
        }
        if (s->clkcon & SDHC_CLOCK_INT_EN) {
            s->clkcon |= SDHC_CLOCK_INT_STABLE;
        } else {
            s->clkcon &= ~SDHC_CLOCK_INT_STABLE;
        }
        break;
    case SDHC_NORINTSTS:
        if (s->norintstsen & SDHC_NISEN_CARDINT) {
            value &= ~SDHC_NIS_CARDINT;
        }
        s->norintsts &= mask | ~value;
        s->errintsts &= (mask >> 16) | ~(value >> 16);
        if (s->errintsts) {
            s->norintsts |= SDHC_NIS_ERR;
        } else {
            s->norintsts &= ~SDHC_NIS_ERR;
        }
        sdhci_update_irq(s);
        break;
    case SDHC_NORINTSTSEN:
        MASKED_WRITE(s->norintstsen, mask, value);
        MASKED_WRITE(s->errintstsen, mask >> 16, value >> 16);
        if (s->ti_k3) {
            /* bit 15: "fixed 0" / reserved (sheets 159/160) */
            s->norintstsen &= 0x7fff;
            s->errintstsen &= 0x7fff;
        }
        s->norintsts &= s->norintstsen;
        s->errintsts &= s->errintstsen;
        if (s->errintsts) {
            s->norintsts |= SDHC_NIS_ERR;
        } else {
            s->norintsts &= ~SDHC_NIS_ERR;
        }
        /*
         * Quirk for Raspberry Pi: pending card insert interrupt
         * appears when first enabled after power on
         */
        if ((s->norintstsen & SDHC_NISEN_INSERT) && s->pending_insert_state) {
            assert(s->pending_insert_quirk);
            s->norintsts |= SDHC_NIS_INSERT;
            s->pending_insert_state = false;
        }
        sdhci_update_irq(s);
        break;
    case SDHC_NORINTSIGEN:
        MASKED_WRITE(s->norintsigen, mask, value);
        MASKED_WRITE(s->errintsigen, mask >> 16, value >> 16);
        if (s->ti_k3) {
            s->norintsigen &= 0x7fff;
            s->errintsigen &= 0x7fff;
        }
        sdhci_update_irq(s);
        break;
    case SDHC_ADMAERR:
        if (s->ti_k3) {
            /* ADMA_ERR_STATUS: access R (sheets 159/160); HW-VERIFY above */
            break;
        }
        MASKED_WRITE(s->admaerr, mask, value);
        break;
    case SDHC_ADMASYSADDR:
        s->admasysaddr = (s->admasysaddr & (0xFFFFFFFF00000000ULL |
                (uint64_t)mask)) | (uint64_t)value;
        if (sdhci_version4_enabled(s) &&
            !sdhci_64bit_addressing_enabled(s) &&
            !(mask & 0xff000000) && s->sdma_boundary_paused &&
            sdhci_sdma_transfer_active(s)) {
            sdhci_resume_sdma_transfer(s);
        }
        break;
    case SDHC_ADMASYSADDR + 4:
        s->admasysaddr = (s->admasysaddr & (0x00000000FFFFFFFFULL |
                ((uint64_t)mask << 32))) | ((uint64_t)value << 32);
        /* A completed selected-address write resumes boundary-stopped SDMA */
        if (sdhci_version4_enabled(s) &&
            sdhci_64bit_addressing_enabled(s) &&
            !(mask & 0xff000000) && s->sdma_boundary_paused &&
            sdhci_sdma_transfer_active(s)) {
            sdhci_resume_sdma_transfer(s);
        }
        break;
    case SDHC_FEAER:
        if (s->ti_k3) {
            /* AUTOCMD_ERR_STS: 15:8 and 6 reserved */
            value &= 0xffff0000 | TI_K3_ACMDERR_MASK;
        }
        s->acmd12errsts |= value;
        s->errintsts |= (value >> 16) & s->errintstsen;
        if (s->acmd12errsts) {
            s->errintsts |= SDHC_EIS_CMD12ERR;
        }
        if (s->errintsts) {
            s->norintsts |= SDHC_NIS_ERR;
        }
        sdhci_update_irq(s);
        break;
    case SDHC_ACMD12ERRSTS: {
        uint16_t hostctl2_mask = mask >> 16;
        uint16_t hostctl2_value = value >> 16;

        if (!s->ti_k3) {
            /* TI: AUTOCMD_ERR_STS is access R (sheets 159/160) */
            MASKED_WRITE(s->acmd12errsts, mask, value & UINT16_MAX);
        }
        if (s->ti_k3 && !(hostctl2_mask & 0x00ff)) {
            /*
             * Sampling Clock Select: "Writing 1 to this bit is meaningless
             * and ignored", a 0 clears it; Execute Tuning written 0 aborts
             * the procedure, which resets the tuning circuit (sheets
             * 159/160 HOST_CONTROL2[7:6])
             */
            if (!(s->hostctl2 & R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK)) {
                hostctl2_value &= ~R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK;
            }
            if ((s->hostctl2 & R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK) &&
                !(hostctl2_value & R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK)) {
                hostctl2_value &= ~R_SDHC_HOSTCTL2_SAMPLING_CLKSEL_MASK;
            }
        }
        if ((hostctl2_value & ~hostctl2_mask & R_SDHC_HOSTCTL2_EXECUTE_TUNING_MASK)
            && !FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, EXECUTE_TUNING)) {
            s->tuning_left = s->tuning_count;
        }
        if (s->uhs_mode < UHS_I) {
            /*
             * Version 4 fields are writable even without UHS-I. Preserve all
             * other Host Control 2 bits when UHS-I is not supported.
             */
            uint16_t independent = R_SDHC_HOSTCTL2_VERSION4_MASK |
                                   R_SDHC_HOSTCTL2_ADDRESSING_64_MASK;

            hostctl2_mask |= ~independent;
            hostctl2_value &= independent;
        }
        MASKED_WRITE(s->hostctl2, hostctl2_mask, hostctl2_value);

        if (s->uhs_mode >= UHS_I) {
            if (FIELD_EX32(s->hostctl2, SDHC_HOSTCTL2, V18_ENA)) {
                sdbus_set_voltage(&s->sdbus, SD_VOLTAGE_1_8V);
            } else {
                sdbus_set_voltage(&s->sdbus, SD_VOLTAGE_3_3V);
            }
        }
        break;
    }

    case SDHC_CAPAB:
    case SDHC_CAPAB + 4:
    case SDHC_MAXCURR:
    case SDHC_MAXCURR + 4:
        qemu_log_mask(LOG_GUEST_ERROR, "SDHC wr_%ub @0x%02" HWADDR_PRIx
                      " <- 0x%08x read-only\n", size, offset, value >> shift);
        break;

    default:
        if (s->ti_k3 && sdhci_ti_write(s, offset & ~0x3, mask, value)) {
            break;
        }
        qemu_log_mask(LOG_UNIMP, "SDHC wr_%ub @0x%02" HWADDR_PRIx " <- 0x%08x "
                      "not implemented\n", size, offset, value >> shift);
        break;
    }
    sdhci_ti_apply_preset(s);
    trace_sdhci_access("wr", size << 3, offset, "<-",
                       value >> shift, value >> shift);
}

/*
 * 8- and 16-bit accesses are taken as on a standard host (Linux's sdhci
 * core reads and writes the 8- and 16-bit registers by size, also through
 * TI's sdhci_am654 glue), so a TI K3 host takes them too.
 * HW-VERIFY(mmc-access): the TI K3 configuration bus takes 8- and 16-bit
 * accesses to the host registers; TI: J784S4 TRM 12.3.6.1.1 gives the
 * configuration bus as 32-bit aligned accesses only; check: on a board,
 * a byte read of HOST_CONTROL1 (offset 28h) and a 16-bit read of
 * NORMAL_INTR_STS (30h) against the 32-bit read of the same word.
 */
static const MemoryRegionOps sdhci_mmio_ops = {
    .read = sdhci_read,
    .write = sdhci_write,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = false
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void sdhci_init_readonly_registers(SDHCIState *s, Error **errp)
{
    ERRP_GUARD();

    switch (s->sd_spec_version) {
    case 2 ... 3:
        break;
    default:
        error_setg(errp, "Only Spec v2/v3 are supported");
        return;
    }
    s->version = (SDHC_HCVER_VENDOR << 8) | (s->sd_spec_version - 1);
    if (s->hcver) {
        s->version = s->hcver;
    }
    if (s->ti_k3) {
        /* the subsystem's CTL_CFG registers give the capabilities */
        return;
    }

    sdhci_check_capareg(s, errp);
    if (*errp) {
        return;
    }
}

/* --- qdev common --- */

void sdhci_initfn(SDHCIState *s)
{
    qbus_init(&s->sdbus, sizeof(s->sdbus), TYPE_SDHCI_BUS, DEVICE(s), "sd-bus");

    s->insert_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                   sdhci_raise_insertion_irq, s);
    s->transfer_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     sdhci_data_transfer, s);
    s->cq_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, sdhci_cq_run, s);
    s->cq_ic_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, sdhci_cq_ic_expire, s);
    s->data_timeout_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                         sdhci_data_timeout_expire, s);
    s->cmd_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, sdhci_cmd_line_done, s);
    s->acmd_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, sdhci_acmd_line_done, s);

    s->io_ops = &sdhci_mmio_ops;
}

void sdhci_uninitfn(SDHCIState *s)
{
    timer_free(s->insert_timer);
    timer_free(s->transfer_timer);
    timer_free(s->cq_timer);
    timer_free(s->cq_ic_timer);
    timer_free(s->data_timeout_timer);
    timer_free(s->cmd_timer);
    timer_free(s->acmd_timer);

    g_free(s->fifo_buffer);
    s->fifo_buffer = NULL;
}

void sdhci_common_realize(SDHCIState *s, Error **errp)
{
    ERRP_GUARD();

    sdhci_init_readonly_registers(s, errp);
    if (*errp) {
        return;
    }

    s->buf_maxsz = sdhci_get_fifolen(s);
    s->fifo_buffer = g_malloc0(s->buf_maxsz);

    memory_region_init_io(&s->iomem, OBJECT(s), s->io_ops, s, "sdhci",
                          SDHC_REGISTERS_MAP_SIZE);
    if (s->cqe) {
        memory_region_init_io(&s->cq_iomem, OBJECT(s), &sdhci_cq_ops, s,
                              "sdhci-cqhci", CQ_REGS_SIZE);
    }
}

void sdhci_common_unrealize(SDHCIState *s)
{
    /*
     * This function is expected to be called only once for each class:
     * - SysBus:    via DeviceClass->unrealize(),
     * - PCI:       via PCIDeviceClass->exit().
     * However to avoid double-free and/or use-after-free we still nullify
     * this variable (better safe than sorry!).
     */
    g_free(s->fifo_buffer);
    s->fifo_buffer = NULL;
}

static bool sdhci_hostctl2_vmstate_needed(void *opaque)
{
    SDHCIState *s = opaque;

    return s->hostctl2;
}

static const VMStateDescription sdhci_hostctl2_vmstate = {
    .name = "sdhci/hostctl2",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_hostctl2_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(hostctl2, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool sdhci_pending_insert_vmstate_needed(void *opaque)
{
    SDHCIState *s = opaque;

    return s->pending_insert_state;
}

static bool sdhci_sdma_boundary_paused_vmstate_needed(void *opaque)
{
    SDHCIState *s = opaque;

    return s->sdma_boundary_paused;
}

static int sdhci_pre_load(void *opaque)
{
    SDHCIState *s = opaque;

    s->hostctl2 = 0;
    s->sdma_boundary_paused = false;
    return 0;
}

static int sdhci_post_load(void *opaque, int version_id)
{
    SDHCIState *s = opaque;

    if (!s->sdma_boundary_paused) {
        s->sdma_boundary_paused = sdhci_sdma_transfer_active(s);
    }
    return 0;
}

static const VMStateDescription sdhci_pending_insert_vmstate = {
    .name = "sdhci/pending-insert",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_pending_insert_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(pending_insert_state, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription sdhci_sdma_boundary_paused_vmstate = {
    .name = "sdhci/sdma_boundary_paused",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_sdma_boundary_paused_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(sdma_boundary_paused, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool sdhci_ti_k3_vmstate_needed(void *opaque)
{
    return ((SDHCIState *)opaque)->ti_k3;
}

/* the TI registers; capabilities and presets come back from the SS */
static const VMStateDescription sdhci_ti_k3_vmstate = {
    .name = "sdhci/ti-k3",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_ti_k3_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(ti_vendor, SDHCIState),
        VMSTATE_UINT32(boot_timeout, SDHCIState),
        VMSTATE_UINT8(tuning_left, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool sdhci_cmd_line_vmstate_needed(void *opaque)
{
    SDHCIState *s = opaque;

    return s->cmd_on_line || s->acmd_on_line || s->cmd_waiting;
}

/* TI K3: a command on the CMD line ("cmd-line-ns") */
static const VMStateDescription sdhci_cmd_line_vmstate = {
    .name = "sdhci/cmd-line",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_cmd_line_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(cmd_on_line, SDHCIState),
        VMSTATE_UINT32(line_arg, SDHCIState),
        VMSTATE_TIMER_PTR(cmd_timer, SDHCIState),
        VMSTATE_BOOL(acmd_on_line, SDHCIState),
        VMSTATE_BOOL(cmd_waiting, SDHCIState),
        VMSTATE_UINT16(acmd_line_err, SDHCIState),
        VMSTATE_TIMER_PTR(acmd_timer, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool sdhci_gap_paused_vmstate_needed(void *opaque)
{
    return ((SDHCIState *)opaque)->gap_paused;
}

static const VMStateDescription sdhci_gap_paused_vmstate = {
    .name = "sdhci/gap-paused",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_gap_paused_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(gap_paused, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

static bool sdhci_data_timeout_vmstate_needed(void *opaque)
{
    return timer_pending(((SDHCIState *)opaque)->data_timeout_timer);
}

/* TI K3: a read waiting for data that has not come */
static const VMStateDescription sdhci_data_timeout_vmstate = {
    .name = "sdhci/data-timeout",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = sdhci_data_timeout_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(data_timeout_timer, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
};

/* TI K3: ADMA3, the pads' switch and an armed "inject-error" */
static const VMStateDescription sdhci_ti_k3_dma_vmstate = {
    .name = "sdhci/adma3",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = sdhci_ti_k3_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(adma3_addr, SDHCIState),
        VMSTATE_BOOL(adma3_active, SDHCIState),
        VMSTATE_BOOL(adma3_pending, SDHCIState),
        VMSTATE_BOOL(adma3_last, SDHCIState),
        VMSTATE_BOOL(pads_off, SDHCIState),
        VMSTATE_UINT32(inject_error, SDHCIState),
        VMSTATE_UINT32(inject_now, SDHCIState),
        VMSTATE_UINT16_V(adma3_err0, SDHCIState, 2),
        VMSTATE_END_OF_LIST()
    },
};

const VMStateDescription sdhci_vmstate = {
    .name = "sdhci",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = sdhci_pre_load,
    .post_load = sdhci_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(sdmasysad, SDHCIState),
        VMSTATE_UINT16(blksize, SDHCIState),
        VMSTATE_UINT16(blkcnt, SDHCIState),
        VMSTATE_UINT32(argument, SDHCIState),
        VMSTATE_UINT16(trnmod, SDHCIState),
        VMSTATE_UINT16(cmdreg, SDHCIState),
        VMSTATE_UINT32_ARRAY(rspreg, SDHCIState, 4),
        VMSTATE_UINT32(prnsts, SDHCIState),
        VMSTATE_UINT8(hostctl1, SDHCIState),
        VMSTATE_UINT8(pwrcon, SDHCIState),
        VMSTATE_UINT8(blkgap, SDHCIState),
        VMSTATE_UINT8(wakcon, SDHCIState),
        VMSTATE_UINT16(clkcon, SDHCIState),
        VMSTATE_UINT8(timeoutcon, SDHCIState),
        VMSTATE_UINT8(admaerr, SDHCIState),
        VMSTATE_UINT16(norintsts, SDHCIState),
        VMSTATE_UINT16(errintsts, SDHCIState),
        VMSTATE_UINT16(norintstsen, SDHCIState),
        VMSTATE_UINT16(errintstsen, SDHCIState),
        VMSTATE_UINT16(norintsigen, SDHCIState),
        VMSTATE_UINT16(errintsigen, SDHCIState),
        VMSTATE_UINT16(acmd12errsts, SDHCIState),
        VMSTATE_UINT16(data_count, SDHCIState),
        VMSTATE_UINT64(admasysaddr, SDHCIState),
        VMSTATE_UINT8(stopped_state, SDHCIState),
        VMSTATE_VBUFFER_UINT32(fifo_buffer, SDHCIState, 1, NULL, buf_maxsz),
        VMSTATE_TIMER_PTR(insert_timer, SDHCIState),
        VMSTATE_TIMER_PTR(transfer_timer, SDHCIState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &sdhci_hostctl2_vmstate,
        &sdhci_pending_insert_vmstate,
        &sdhci_sdma_boundary_paused_vmstate,
        &sdhci_ti_k3_vmstate,
        &sdhci_gap_paused_vmstate,
        &sdhci_ti_k3_dma_vmstate,
        &sdhci_cqe_vmstate,
        &sdhci_data_timeout_vmstate,
        &sdhci_cmd_line_vmstate,
        NULL
    },
};

void sdhci_common_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
    dc->vmsd = &sdhci_vmstate;
    device_class_set_legacy_reset(dc, sdhci_poweron_reset);
}

/* --- qdev SysBus --- */

static const Property sdhci_sysbus_properties[] = {
    DEFINE_SDHCI_COMMON_PROPERTIES(SDHCIState),
    DEFINE_PROP_BOOL("pending-insert-quirk", SDHCIState, pending_insert_quirk,
                     false),
    /*
     * SD Bus Power sticks with no card in the slot. For hosts whose driver
     * powers the bus up once before it looks at Card Inserted (TI's
     * sdhci_am654 polls the bit for 1.5 s); off by default.
     */
    DEFINE_PROP_BOOL("power-without-card", SDHCIState, power_without_card,
                     false),
    /*
     * SD Bus Power 1 -> 0 (a Power Control write) resets the SD card on
     * the bus, as cutting its supply does; not an eMMC. Off by default.
     */
    DEFINE_PROP_BOOL("bus-power-resets-card", SDHCIState,
                     bus_power_resets_card, false),
    /* Host Control 1 CD_SIG_SEL/CD_TEST_LEVEL honoured; off by default */
    DEFINE_PROP_BOOL("cd-test", SDHCIState, cd_test, false),
    /*
     * ADMA2 chains without an INT descriptor run to completion in one go
     * instead of SDHC_ADMA_DESCS_PER_DELAY descriptors per timer tick
     * (TI's K3 SoCs); off by default.
     */
    DEFINE_PROP_BOOL("adma-unpaced", SDHCIState, adma_unpaced, false),
    /*
     * MemTxAttrs.requester_id of its DMA reads and writes of memory;
     * 0 (the default): none, the attributes as before.
     */
    DEFINE_PROP_UINT16("requester-id-rd", SDHCIState, requester_id_rd, 0),
    DEFINE_PROP_UINT16("requester-id-wr", SDHCIState, requester_id_wr, 0),
    DEFINE_PROP_STRING("dma-master", SDHCIState, dma_master),
    DEFINE_PROP_LINK("dma", SDHCIState,
                     dma_mr, TYPE_MEMORY_REGION, MemoryRegion *),
    DEFINE_PROP_BOOL("wp-inverted", SDHCIState,
                     wp_inverted, false),
    /* TI K3 MMCSD extensions (see "TI K3 MMCSD" above); off by default */
    DEFINE_PROP_BOOL("ti-k3", SDHCIState, ti_k3, false),
    DEFINE_PROP_UINT16("hcver", SDHCIState, hcver, 0),
    /* eMMC command queueing engine, region "sdhci-cqhci" (mmio 1) */
    DEFINE_PROP_BOOL("cqe", SDHCIState, cqe, false),
};

static void sdhci_sysbus_init(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);

    sdhci_initfn(s);
    qdev_init_gpio_in_named(DEVICE(obj), sdhci_set_data_crc_error,
                            "data-crc-error", 1);
    /* see SDHCIState.inject_error; settable at run time (qom-set) */
    object_property_add_uint32_ptr(obj, "inject-error", &s->inject_error,
                                   OBJ_PROP_FLAG_READWRITE);
    /* see SDHCIState.cmd_line_ns; settable at run time (qom-set) */
    object_property_add_uint32_ptr(obj, "cmd-line-ns", &s->cmd_line_ns,
                                   OBJ_PROP_FLAG_READWRITE);
}

static void sdhci_sysbus_finalize(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);

    sdhci_uninitfn(s);
}

static void sdhci_sysbus_realize(DeviceState *dev, Error **errp)
{
    ERRP_GUARD();
    SDHCIState *s = SYSBUS_SDHCI(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    sdhci_common_realize(s, errp);
    if (*errp) {
        return;
    }

    if (s->dma_mr) {
        s->dma_as = &s->sysbus_dma_as;
        address_space_init(s->dma_as, s->dma_mr, "sdhci-dma");
    } else {
        /* use system_memory() if property "dma" not set */
        s->dma_as = &address_space_memory;
    }

    sysbus_init_irq(sbd, &s->irq);

    sysbus_init_mmio(sbd, &s->iomem);
    if (s->cqe) {
        sysbus_init_mmio(sbd, &s->cq_iomem);
    }
}

static void sdhci_sysbus_unrealize(DeviceState *dev)
{
    SDHCIState *s = SYSBUS_SDHCI(dev);

    sdhci_common_unrealize(s);

     if (s->dma_mr) {
        address_space_destroy(s->dma_as);
    }
}

static void sdhci_sysbus_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, sdhci_sysbus_properties);
    dc->realize = sdhci_sysbus_realize;
    dc->unrealize = sdhci_sysbus_unrealize;

    sdhci_common_class_init(klass, data);
}

/* --- qdev bus master --- */

static void sdhci_bus_class_init(ObjectClass *klass, const void *data)
{
    SDBusClass *sbc = SD_BUS_CLASS(klass);

    sbc->set_inserted = sdhci_set_inserted;
    sbc->set_readonly = sdhci_set_readonly;
}

/* --- qdev i.MX eSDHC --- */

#define ESDHC_MIX_CTRL                  0x48

#define ESDHC_VENDOR_SPEC               0xc0
#define ESDHC_FRC_SDCLK_ON              (1 << 8)

#define ESDHC_DLL_CTRL                  0x60

#define ESDHC_TUNING_CTRL               0xcc
#define ESDHC_TUNE_CTRL_STATUS          0x68
#define ESDHC_WTMK_LVL                  0x44

/* Undocumented register used by guests working around erratum ERR004536 */
#define ESDHC_UNDOCUMENTED_REG27        0x6c

#define ESDHC_CTRL_4BITBUS              (0x1 << 1)
#define ESDHC_CTRL_8BITBUS              (0x2 << 1)

#define ESDHC_PRNSTS_SDSTB              (1 << 3)
#define ESDHC_PRNSTS_CLOCK_GATE_OFF     BIT(7)

static uint64_t esdhc_read(void *opaque, hwaddr offset, unsigned size)
{
    SDHCIState *s = SYSBUS_SDHCI(opaque);
    uint32_t ret;
    uint16_t hostctl1;

    switch (offset) {
    default:
        return sdhci_read(opaque, offset, size);

    case SDHC_HOSTCTL:
        /*
         * For a detailed explanation on the following bit
         * manipulation code see comments in a similar part of
         * esdhc_write()
         */
        hostctl1 = SDHC_DMA_TYPE(s->hostctl1) << (8 - 3);

        if (s->hostctl1 & SDHC_CTRL_8BITBUS) {
            hostctl1 |= ESDHC_CTRL_8BITBUS;
        }

        if (s->hostctl1 & SDHC_CTRL_4BITBUS) {
            hostctl1 |= ESDHC_CTRL_4BITBUS;
        }

        ret  = hostctl1;
        ret |= (uint32_t)s->blkgap << 16;
        ret |= (uint32_t)s->wakcon << 24;

        break;

    case SDHC_PRNSTS:
        /* Add SDSTB (SD Clock Stable) bit to PRNSTS */
        ret = sdhci_read(opaque, offset, size) & ~ESDHC_PRNSTS_SDSTB;
        if (s->clkcon & SDHC_CLOCK_INT_STABLE) {
            ret |= ESDHC_PRNSTS_SDSTB;
        }
        break;

    case ESDHC_VENDOR_SPEC:
        ret = s->vendor_spec;
        break;
    case ESDHC_DLL_CTRL:
    case ESDHC_TUNE_CTRL_STATUS:
    case ESDHC_UNDOCUMENTED_REG27:
    case ESDHC_TUNING_CTRL:
    case ESDHC_MIX_CTRL:
    case ESDHC_WTMK_LVL:
        ret = 0;
        break;
    }

    return ret;
}

static void
esdhc_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    SDHCIState *s = SYSBUS_SDHCI(opaque);
    uint8_t hostctl1;
    uint32_t value = (uint32_t)val;

    switch (offset) {
    case ESDHC_DLL_CTRL:
    case ESDHC_TUNE_CTRL_STATUS:
    case ESDHC_UNDOCUMENTED_REG27:
    case ESDHC_TUNING_CTRL:
    case ESDHC_WTMK_LVL:
        break;

    case ESDHC_VENDOR_SPEC:
        s->vendor_spec = value;
        if (value & ESDHC_FRC_SDCLK_ON) {
            s->prnsts &= ~ESDHC_PRNSTS_CLOCK_GATE_OFF;
        } else {
            s->prnsts |= ESDHC_PRNSTS_CLOCK_GATE_OFF;
        }
        break;

    case SDHC_HOSTCTL:
        /*
         * Here's What ESDHCI has at offset 0x28 (SDHC_HOSTCTL)
         *
         *       7         6     5      4      3      2        1      0
         * |-----------+--------+--------+-----------+----------+---------|
         * | Card      | Card   | Endian | DATA3     | Data     | Led     |
         * | Detect    | Detect | Mode   | as Card   | Transfer | Control |
         * | Signal    | Test   |        | Detection | Width    |         |
         * | Selection | Level  |        | Pin       |          |         |
         * |-----------+--------+--------+-----------+----------+---------|
         *
         * and 0x29
         *
         *  15      10 9    8
         * |----------+------|
         * | Reserved | DMA  |
         * |          | Sel. |
         * |          |      |
         * |----------+------|
         *
         * and here's what SDCHI spec expects those offsets to be:
         *
         * 0x28 (Host Control Register)
         *
         *     7        6         5       4  3      2         1        0
         * |--------+--------+----------+------+--------+----------+---------|
         * | Card   | Card   | Extended | DMA  | High   | Data     | LED     |
         * | Detect | Detect | Data     | Sel. | Speed  | Transfer | Control |
         * | Signal | Test   | Transfer |      | Enable | Width    |         |
         * | Sel.   | Level  | Width    |      |        |          |         |
         * |--------+--------+----------+------+--------+----------+---------|
         *
         * and 0x29 (Power Control Register)
         *
         * |----------------------------------|
         * | Power Control Register           |
         * |                                  |
         * | Description omitted,             |
         * | since it has no analog in ESDHCI |
         * |                                  |
         * |----------------------------------|
         *
         * Since offsets 0x2A and 0x2B should be compatible between
         * both IP specs we only need to reconcile least 16-bit of the
         * word we've been given.
         */

        /*
         * First, save bits 7 6 and 0 since they are identical
         */
        hostctl1 = value & (SDHC_CTRL_LED |
                            SDHC_CTRL_CDTEST_INS |
                            SDHC_CTRL_CDTEST_EN);
        /*
         * Second, split "Data Transfer Width" from bits 2 and 1 in to
         * bits 5 and 1
         */
        if (value & ESDHC_CTRL_8BITBUS) {
            hostctl1 |= SDHC_CTRL_8BITBUS;
        }

        if (value & ESDHC_CTRL_4BITBUS) {
            hostctl1 |= ESDHC_CTRL_4BITBUS;
        }

        /*
         * Third, move DMA select from bits 9 and 8 to bits 4 and 3
         */
        hostctl1 |= SDHC_DMA_TYPE(value >> (8 - 3));

        /*
         * Now place the corrected value into low 16-bit of the value
         * we are going to give standard SDHCI write function
         *
         * NOTE: This transformation should be the inverse of what can
         * be found in drivers/mmc/host/sdhci-esdhc-imx.c in Linux
         * kernel
         */
        value &= ~UINT16_MAX;
        value |= hostctl1;
        value |= (uint16_t)s->pwrcon << 8;

        sdhci_write(opaque, offset, value, size);
        break;

    case SDHC_BLKSIZE:
        /*
         * ESDHCI does not implement "Host SDMA Buffer Boundary", and
         * Linux driver will try to zero this field out which will
         * break the rest of SDHCI emulation.
         *
         * Linux defaults to maximum possible setting (512K boundary)
         * and it seems to be the only option that i.MX IP implements,
         * so we artificially set it to that value.
         */
        val |= 0x7 << 12;
        /* FALLTHROUGH */
    default:
        sdhci_write(opaque, offset, val, size);
        break;
    }
}

static const MemoryRegionOps esdhc_mmio_be_ops = {
    .read = esdhc_read,
    .write = esdhc_write,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = false
    },
    .endianness = DEVICE_BIG_ENDIAN,
};

static void fsl_esdhc_be_init(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);
    DeviceState *dev = DEVICE(obj);

    s->io_ops = &esdhc_mmio_be_ops;
    s->quirks = SDHCI_QUIRK_NO_BUSY_IRQ;
    qdev_prop_set_uint8(dev, "sd-spec-version", 2);
}

static const MemoryRegionOps esdhc_mmio_le_ops = {
    .read = esdhc_read,
    .write = esdhc_write,
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = false
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void fsl_esdhc_le_init(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);
    DeviceState *dev = DEVICE(obj);

    s->io_ops = &esdhc_mmio_le_ops;
    s->quirks = SDHCI_QUIRK_NO_BUSY_IRQ;
    qdev_prop_set_uint8(dev, "sd-spec-version", 2);
}

static void
usdhc_write(void *opaque, hwaddr offset, uint64_t val, unsigned size)
{
    SDHCIState *s = SYSBUS_SDHCI(opaque);
    uint32_t value = (uint32_t)val;

    switch (offset) {
    case ESDHC_MIX_CTRL:
        /*
         * So, when SD/MMC stack in Linux tries to write to "Transfer
         * Mode Register", uSDHC i.MX quirk code will translate it
         * into a write to ESDHC_MIX_CTRL, so we do the opposite in
         * order to get where we started.
         *
         * Note that Auto CMD23 Enable bit is located in a wrong place
         * on i.MX, but since it is not used by QEMU we do not care.
         *
         * We don't want to call sdhci_write(.., SDHC_TRNMOD, ...)
         * here because it will result in a call to
         * sdhci_send_command(s) which we don't want.
         *
         */
        s->trnmod = value & UINT16_MAX;
        break;

    case SDHC_TRNMOD:
        /*
         * Similar to above, but this time a write to "Command
         * Register" will be translated into a 4-byte write to
         * "Transfer Mode register" where lower 16-bit of value would
         * be set to zero. So what we do is fill those bits with
         * cached value from s->trnmod and let the SDHCI
         * infrastructure handle the rest
         */
        sdhci_write(opaque, offset, val | s->trnmod, size);
        break;

    default:
        esdhc_write(opaque, offset, val, size);
        break;
    }
}

static const MemoryRegionOps usdhc_mmio_ops = {
    .read = esdhc_read,
    .write = usdhc_write,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = false
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void imx_usdhc_init(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);
    DeviceState *dev = DEVICE(obj);

    s->io_ops = &usdhc_mmio_ops;
    s->quirks = SDHCI_QUIRK_NO_BUSY_IRQ;
    qdev_prop_set_uint8(dev, "sd-spec-version", 3);
}

/* --- qdev Samsung s3c --- */

#define S3C_SDHCI_CONTROL2      0x80
#define S3C_SDHCI_CONTROL3      0x84
#define S3C_SDHCI_CONTROL4      0x8c

static uint64_t sdhci_s3c_read(void *opaque, hwaddr offset, unsigned size)
{
    uint64_t ret;

    switch (offset) {
    case S3C_SDHCI_CONTROL2:
    case S3C_SDHCI_CONTROL3:
    case S3C_SDHCI_CONTROL4:
        /* ignore */
        ret = 0;
        break;
    default:
        ret = sdhci_read(opaque, offset, size);
        break;
    }

    return ret;
}

static void sdhci_s3c_write(void *opaque, hwaddr offset, uint64_t val,
                            unsigned size)
{
    switch (offset) {
    case S3C_SDHCI_CONTROL2:
    case S3C_SDHCI_CONTROL3:
    case S3C_SDHCI_CONTROL4:
        /* ignore */
        break;
    default:
        sdhci_write(opaque, offset, val, size);
        break;
    }
}

static const MemoryRegionOps sdhci_s3c_mmio_ops = {
    .read = sdhci_s3c_read,
    .write = sdhci_s3c_write,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
        .unaligned = false
    },
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void sdhci_s3c_init(Object *obj)
{
    SDHCIState *s = SYSBUS_SDHCI(obj);

    s->io_ops = &sdhci_s3c_mmio_ops;
}

static const TypeInfo sdhci_types[] = {
    {
        .name = TYPE_SDHCI_BUS,
        .parent = TYPE_SD_BUS,
        .instance_size = sizeof(SDBus),
        .class_init = sdhci_bus_class_init,
    },
    {
        .name = TYPE_SYSBUS_SDHCI,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(SDHCIState),
        .instance_init = sdhci_sysbus_init,
        .instance_finalize = sdhci_sysbus_finalize,
        .class_init = sdhci_sysbus_class_init,
    },
    {
        .name = TYPE_FSL_ESDHC_BE,
        .parent = TYPE_SYSBUS_SDHCI,
        .instance_init = fsl_esdhc_be_init,
    },
    {
        .name = TYPE_FSL_ESDHC_LE,
        .parent = TYPE_SYSBUS_SDHCI,
        .instance_init = fsl_esdhc_le_init,
    },
    {
        .name = TYPE_IMX_USDHC,
        .parent = TYPE_SYSBUS_SDHCI,
        .instance_init = imx_usdhc_init,
    },
    {
        .name = TYPE_S3C_SDHCI,
        .parent = TYPE_SYSBUS_SDHCI,
        .instance_init = sdhci_s3c_init,
    },
};

DEFINE_TYPES(sdhci_types)
