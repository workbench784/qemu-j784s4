/*
 * Header file for the Xilinx Versal's OSPI controller
 *
 * Copyright (C) 2021 Xilinx Inc
 * Written by Francisco Iglesias <francisco.iglesias@xilinx.com>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

/*
 * This is a model of Xilinx Versal's Octal SPI flash memory controller
 * documented in Versal's Technical Reference manual [1] and the Versal ACAP
 * Register reference [2].
 *
 * References:
 *
 * [1] Versal ACAP Technical Reference Manual,
 *     https://www.xilinx.com/support/documentation/architecture-manuals/am011-versal-acap-trm.pdf
 *
 * [2] Versal ACAP Register Reference,
 *     https://docs.xilinx.com/r/en-US/am012-versal-register-reference/OSPI-Module
 *
 *
 * QEMU interface:
 * + sysbus MMIO region 0: MemoryRegion for the device's registers
 * + sysbus MMIO region 1: MemoryRegion for flash memory linear address space
 *   (data transfer).
 * + sysbus IRQ 0: Device interrupt.
 * + Named GPIO input "ospi-mux-sel": 0: enables indirect access mode
 *   and 1: enables direct access mode.
 * + Property "dac-with-indac": Allow both direct accesses and indirect
 *   accesses simultaneously.
 * + Property "indac-write-disabled": Disable indirect access writes.
 * + Property "dac-size": size of the linear address space (region 1),
 *   default 512 MiB (Versal); TI's K3 SoCs have 4 GiB.
 * + Property "dac-at-reset": direct access is enabled from reset, for SoCs
 *   without Versal's "ospi-mux-sel" line (default off).
 * + Property "indac-busy-only": accesses in the indirect trigger range are
 *   indirect only while an indirect transfer is under way (default off).
 * + Property "module-id": the MODULE_ID register's value (default 0x300,
 *   Versal; TI's J784S4 TRM gives 0x03000300).
 * + Property "dummy-cycles": send the configured dummy cycles to the flash,
 *   as zero bytes (cycles x lines / 8, m25p80's convention) (default off,
 *   as before: Versal's default flash model expects none).
 * + Property "ti-k3" (default off): TI's K3 controller functions; with it:
 *   - Named GPIO outputs "dma-req" 0 (single) and 1 (burst): the DMA
 *     peripheral request lines (CONFIG ENB_DMA_IF, DMA_PERIPH_CONFIG).
 *   - Named GPIO outputs "wp-out", "reset-out", "hold-out": the flash's
 *     WP#, RESET# and HOLD# pins as CONFIG drives them (low: active);
 *     "reset-out" has four lines, one per device (TI_OSPI_RESET_OUTS);
 *     "reset-dq3" 0-3: the reset on DQ3 (CONFIG RESET_CFG 0).
 *   - Named GPIO inputs "ss-in" (n_ss_in; low: a mode fault) and
 *     "ecc-fail" (the flash's ECC_FAIL pin; low: an ECC failure).
 *   - Clock input "rclk": OSPI_RCLK, the reference clock, for the virtual
 *     time of the polling phase and of legacy mode's serialiser; while it
 *     is unconnected or stopped, property "ref-clk-hz" gives the rate.
 */

#ifndef XLNX_VERSAL_OSPI_H
#define XLNX_VERSAL_OSPI_H

#include "hw/core/register.h"
#include "hw/ssi/ssi.h"
#include "qemu/fifo8.h"
#include "hw/dma/xlnx_csu_dma.h"
#include "hw/core/clock.h"

#define TYPE_XILINX_VERSAL_OSPI "xlnx.versal-ospi"

OBJECT_DECLARE_SIMPLE_TYPE(XlnxVersalOspi, XILINX_VERSAL_OSPI)

#define XILINX_VERSAL_OSPI_R_MAX (0xfc / 4 + 1)
/* TI: reset outputs, one per device (TRM 12.3.2.3.13) */
#define TI_OSPI_RESET_OUTS 4

/*
 * Indirect operations
 */
typedef struct IndOp {
    uint32_t flash_addr;
    uint32_t num_bytes;
    uint32_t done_bytes;
    bool completed;
} IndOp;

struct XlnxVersalOspi {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    MemoryRegion iomem_dac;

    uint8_t num_cs;
    qemu_irq *cs_lines;

    SSIBus *spi;

    Fifo8 rx_fifo;
    Fifo8 tx_fifo;

    Fifo8 rx_sram;
    Fifo8 tx_sram;

    qemu_irq irq;

    XlnxCSUDMA *dma_src;
    bool ind_write_disabled;
    bool dac_with_indac;
    bool dac_enable;
    bool src_dma_inprog;
    bool dac_at_reset;
    bool indac_busy_only;
    bool dummy_cycles;
    bool dual_opcode;
    /*
     * TI (property "ti-dll"): the PHY's DLLs as TI's TRM gives them
     * (ospi_ti_dll_update() in the .c); off: Versal's (locked from reset)
     */
    bool ti_dll;
    /*
     * TI (property "ti-k3"): the controller's functions as TI's TRM
     * SPRUJ52E 12.3.2 and register sheets 122/123 give them where they
     * differ from or go past Versal's model (mode bits, XIP, auto HW
     * polling, STIG completion interrupt, SRAM partition and fill level in
     * SRAM locations, watermarks, AHB error responses, WP# pin); see
     * "TI's controller" in the .c. Off: Versal's behaviour.
     */
    bool ti_k3;
    bool xip_active;
    qemu_irq wp_out;
    /*
     * TI ("ti-k3"), the functions in virtual time and the bus-side queue
     * (see "TI's controller" in the .c): auto HW polling as a timer-driven
     * phase, the bus side of the two queued indirect reads, legacy SPI
     * mode's small FIFOs and serialiser, the DMA peripheral request lines
     * and the RESET/HOLD pins.
     */
    uint32_t ref_clk_hz;
    Clock *rclk;
    QEMUTimer *poll_timer;
    bool polling;
    bool poll_ahb_cs;
    uint32_t poll_n;
    uint32_t poll_ok;
    uint64_t poll_addr;
    uint8_t rd_bus_n;
    uint32_t rd_bus_left[2];
    bool wr_burst;
    Fifo8 leg_tx;
    Fifo8 leg_rx;
    QEMUTimer *leg_timer;
    bool leg_cs;
    /* legacy mode: when and on which device the chip select went inactive */
    int64_t leg_off_ns;
    uint32_t leg_off_cs;
    /* a CONFIG write clearing HOLD_PIN (pre_write to post_write only) */
    bool ti_hold_released;
    qemu_irq dma_req[2];
    qemu_irq reset_out[TI_OSPI_RESET_OUTS];
    qemu_irq reset_dq3[TI_OSPI_RESET_OUTS];
    qemu_irq hold_out;
    uint64_t dac_size;
    uint32_t module_id;

    IndOp rd_ind_op[2];
    IndOp wr_ind_op[2];

    uint32_t regs[XILINX_VERSAL_OSPI_R_MAX];
    RegisterInfo regs_info[XILINX_VERSAL_OSPI_R_MAX];

    /* Maximum inferred membank size is 512 bytes */
    uint8_t stig_membank[512];
};

/* the controller alone back to its reset state (the bus is not reset) */
void xlnx_versal_ospi_module_reset(DeviceState *dev);

#endif /* XLNX_VERSAL_OSPI_H */
