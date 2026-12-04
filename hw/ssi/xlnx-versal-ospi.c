/*
 * QEMU model of Xilinx Versal's OSPI controller.
 *
 * Copyright (c) 2021 Xilinx Inc.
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
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "qemu/timer.h"
#include "hw/ssi/xlnx-versal-ospi.h"

#ifndef XILINX_VERSAL_OSPI_ERR_DEBUG
#define XILINX_VERSAL_OSPI_ERR_DEBUG 0
#endif

REG32(CONFIG_REG, 0x0)
    FIELD(CONFIG_REG, IDLE_FLD, 31, 1)
    FIELD(CONFIG_REG, DUAL_BYTE_OPCODE_EN_FLD, 30, 1)
    FIELD(CONFIG_REG, CRC_ENABLE_FLD, 29, 1)
    FIELD(CONFIG_REG, CONFIG_RESV2_FLD, 26, 3)
    FIELD(CONFIG_REG, PIPELINE_PHY_FLD, 25, 1)
    FIELD(CONFIG_REG, ENABLE_DTR_PROTOCOL_FLD, 24, 1)
    FIELD(CONFIG_REG, ENABLE_AHB_DECODER_FLD, 23, 1)
    FIELD(CONFIG_REG, MSTR_BAUD_DIV_FLD, 19, 4)
    FIELD(CONFIG_REG, ENTER_XIP_MODE_IMM_FLD, 18, 1)
    FIELD(CONFIG_REG, ENTER_XIP_MODE_FLD, 17, 1)
    FIELD(CONFIG_REG, ENB_AHB_ADDR_REMAP_FLD, 16, 1)
    FIELD(CONFIG_REG, ENB_DMA_IF_FLD, 15, 1)
    FIELD(CONFIG_REG, WR_PROT_FLASH_FLD, 14, 1)
    FIELD(CONFIG_REG, PERIPH_CS_LINES_FLD, 10, 4)
    FIELD(CONFIG_REG, PERIPH_SEL_DEC_FLD, 9, 1)
    FIELD(CONFIG_REG, ENB_LEGACY_IP_MODE_FLD, 8, 1)
    FIELD(CONFIG_REG, ENB_DIR_ACC_CTLR_FLD, 7, 1)
    FIELD(CONFIG_REG, RESET_CFG_FLD, 6, 1)
    FIELD(CONFIG_REG, RESET_PIN_FLD, 5, 1)
    FIELD(CONFIG_REG, HOLD_PIN_FLD, 4, 1)
    FIELD(CONFIG_REG, PHY_MODE_ENABLE_FLD, 3, 1)
    FIELD(CONFIG_REG, SEL_CLK_PHASE_FLD, 2, 1)
    FIELD(CONFIG_REG, SEL_CLK_POL_FLD, 1, 1)
    FIELD(CONFIG_REG, ENB_SPI_FLD, 0, 1)
REG32(DEV_INSTR_RD_CONFIG_REG, 0x4)
    FIELD(DEV_INSTR_RD_CONFIG_REG, RD_INSTR_RESV5_FLD, 29, 3)
    FIELD(DEV_INSTR_RD_CONFIG_REG, DUMMY_RD_CLK_CYCLES_FLD, 24, 5)
    FIELD(DEV_INSTR_RD_CONFIG_REG, RD_INSTR_RESV4_FLD, 21, 3)
    FIELD(DEV_INSTR_RD_CONFIG_REG, MODE_BIT_ENABLE_FLD, 20, 1)
    FIELD(DEV_INSTR_RD_CONFIG_REG, RD_INSTR_RESV3_FLD, 18, 2)
    FIELD(DEV_INSTR_RD_CONFIG_REG, DATA_XFER_TYPE_EXT_MODE_FLD, 16, 2)
    FIELD(DEV_INSTR_RD_CONFIG_REG, RD_INSTR_RESV2_FLD, 14, 2)
    FIELD(DEV_INSTR_RD_CONFIG_REG, ADDR_XFER_TYPE_STD_MODE_FLD, 12, 2)
    FIELD(DEV_INSTR_RD_CONFIG_REG, PRED_DIS_FLD, 11, 1)
    FIELD(DEV_INSTR_RD_CONFIG_REG, DDR_EN_FLD, 10, 1)
    FIELD(DEV_INSTR_RD_CONFIG_REG, INSTR_TYPE_FLD, 8, 2)
    FIELD(DEV_INSTR_RD_CONFIG_REG, RD_OPCODE_NON_XIP_FLD, 0, 8)
REG32(DEV_INSTR_WR_CONFIG_REG, 0x8)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WR_INSTR_RESV4_FLD, 29, 3)
    FIELD(DEV_INSTR_WR_CONFIG_REG, DUMMY_WR_CLK_CYCLES_FLD, 24, 5)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WR_INSTR_RESV3_FLD, 18, 6)
    FIELD(DEV_INSTR_WR_CONFIG_REG, DATA_XFER_TYPE_EXT_MODE_FLD, 16, 2)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WR_INSTR_RESV2_FLD, 14, 2)
    FIELD(DEV_INSTR_WR_CONFIG_REG, ADDR_XFER_TYPE_STD_MODE_FLD, 12, 2)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WR_INSTR_RESV1_FLD, 9, 3)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WEL_DIS_FLD, 8, 1)
    FIELD(DEV_INSTR_WR_CONFIG_REG, WR_OPCODE_FLD, 0, 8)
REG32(DEV_DELAY_REG, 0xc)
    FIELD(DEV_DELAY_REG, D_NSS_FLD, 24, 8)
    FIELD(DEV_DELAY_REG, D_BTWN_FLD, 16, 8)
    FIELD(DEV_DELAY_REG, D_AFTER_FLD, 8, 8)
    FIELD(DEV_DELAY_REG, D_INIT_FLD, 0, 8)
REG32(RD_DATA_CAPTURE_REG, 0x10)
    FIELD(RD_DATA_CAPTURE_REG, RD_DATA_RESV3_FLD, 20, 12)
    FIELD(RD_DATA_CAPTURE_REG, DDR_READ_DELAY_FLD, 16, 4)
    FIELD(RD_DATA_CAPTURE_REG, RD_DATA_RESV2_FLD, 9, 7)
    FIELD(RD_DATA_CAPTURE_REG, DQS_ENABLE_FLD, 8, 1)
    FIELD(RD_DATA_CAPTURE_REG, RD_DATA_RESV1_FLD, 6, 2)
    FIELD(RD_DATA_CAPTURE_REG, SAMPLE_EDGE_SEL_FLD, 5, 1)
    FIELD(RD_DATA_CAPTURE_REG, DELAY_FLD, 1, 4)
    FIELD(RD_DATA_CAPTURE_REG, BYPASS_FLD, 0, 1)
REG32(DEV_SIZE_CONFIG_REG, 0x14)
    FIELD(DEV_SIZE_CONFIG_REG, DEV_SIZE_RESV_FLD, 29, 3)
    FIELD(DEV_SIZE_CONFIG_REG, MEM_SIZE_ON_CS3_FLD, 27, 2)
    FIELD(DEV_SIZE_CONFIG_REG, MEM_SIZE_ON_CS2_FLD, 25, 2)
    FIELD(DEV_SIZE_CONFIG_REG, MEM_SIZE_ON_CS1_FLD, 23, 2)
    FIELD(DEV_SIZE_CONFIG_REG, MEM_SIZE_ON_CS0_FLD, 21, 2)
    FIELD(DEV_SIZE_CONFIG_REG, BYTES_PER_SUBSECTOR_FLD, 16, 5)
    FIELD(DEV_SIZE_CONFIG_REG, BYTES_PER_DEVICE_PAGE_FLD, 4, 12)
    FIELD(DEV_SIZE_CONFIG_REG, NUM_ADDR_BYTES_FLD, 0, 4)
REG32(SRAM_PARTITION_CFG_REG, 0x18)
    FIELD(SRAM_PARTITION_CFG_REG, SRAM_PARTITION_RESV_FLD, 8, 24)
    FIELD(SRAM_PARTITION_CFG_REG, ADDR_FLD, 0, 8)
REG32(IND_AHB_ADDR_TRIGGER_REG, 0x1c)
REG32(DMA_PERIPH_CONFIG_REG, 0x20)
    FIELD(DMA_PERIPH_CONFIG_REG, DMA_PERIPH_RESV2_FLD, 12, 20)
    FIELD(DMA_PERIPH_CONFIG_REG, NUM_BURST_REQ_BYTES_FLD, 8, 4)
    FIELD(DMA_PERIPH_CONFIG_REG, DMA_PERIPH_RESV1_FLD, 4, 4)
    FIELD(DMA_PERIPH_CONFIG_REG, NUM_SINGLE_REQ_BYTES_FLD, 0, 4)
REG32(REMAP_ADDR_REG, 0x24)
REG32(MODE_BIT_CONFIG_REG, 0x28)
    FIELD(MODE_BIT_CONFIG_REG, RX_CRC_DATA_LOW_FLD, 24, 8)
    FIELD(MODE_BIT_CONFIG_REG, RX_CRC_DATA_UP_FLD, 16, 8)
    FIELD(MODE_BIT_CONFIG_REG, CRC_OUT_ENABLE_FLD, 15, 1)
    FIELD(MODE_BIT_CONFIG_REG, MODE_BIT_RESV1_FLD, 11, 4)
    FIELD(MODE_BIT_CONFIG_REG, CHUNK_SIZE_FLD, 8, 3)
    FIELD(MODE_BIT_CONFIG_REG, MODE_FLD, 0, 8)
REG32(SRAM_FILL_REG, 0x2c)
    FIELD(SRAM_FILL_REG, SRAM_FILL_INDAC_WRITE_FLD, 16, 16)
    FIELD(SRAM_FILL_REG, SRAM_FILL_INDAC_READ_FLD, 0, 16)
REG32(TX_THRESH_REG, 0x30)
    FIELD(TX_THRESH_REG, TX_THRESH_RESV_FLD, 5, 27)
    FIELD(TX_THRESH_REG, LEVEL_FLD, 0, 5)
REG32(RX_THRESH_REG, 0x34)
    FIELD(RX_THRESH_REG, RX_THRESH_RESV_FLD, 5, 27)
    FIELD(RX_THRESH_REG, LEVEL_FLD, 0, 5)
REG32(WRITE_COMPLETION_CTRL_REG, 0x38)
    FIELD(WRITE_COMPLETION_CTRL_REG, POLL_REP_DELAY_FLD, 24, 8)
    FIELD(WRITE_COMPLETION_CTRL_REG, POLL_COUNT_FLD, 16, 8)
    FIELD(WRITE_COMPLETION_CTRL_REG, ENABLE_POLLING_EXP_FLD, 15, 1)
    FIELD(WRITE_COMPLETION_CTRL_REG, DISABLE_POLLING_FLD, 14, 1)
    FIELD(WRITE_COMPLETION_CTRL_REG, POLLING_POLARITY_FLD, 13, 1)
    FIELD(WRITE_COMPLETION_CTRL_REG, WR_COMP_CTRL_RESV1_FLD, 12, 1)
    FIELD(WRITE_COMPLETION_CTRL_REG, POLLING_ADDR_EN_FLD, 11, 1)
    FIELD(WRITE_COMPLETION_CTRL_REG, POLLING_BIT_INDEX_FLD, 8, 3)
    FIELD(WRITE_COMPLETION_CTRL_REG, OPCODE_FLD, 0, 8)
REG32(NO_OF_POLLS_BEF_EXP_REG, 0x3c)
REG32(IRQ_STATUS_REG, 0x40)
    FIELD(IRQ_STATUS_REG, IRQ_STAT_RESV_FLD, 20, 12)
    FIELD(IRQ_STATUS_REG, ECC_FAIL_FLD, 19, 1)
    FIELD(IRQ_STATUS_REG, TX_CRC_CHUNK_BRK_FLD, 18, 1)
    FIELD(IRQ_STATUS_REG, RX_CRC_DATA_VAL_FLD, 17, 1)
    FIELD(IRQ_STATUS_REG, RX_CRC_DATA_ERR_FLD, 16, 1)
    FIELD(IRQ_STATUS_REG, IRQ_STAT_RESV1_FLD, 15, 1)
    FIELD(IRQ_STATUS_REG, STIG_REQ_INT_FLD, 14, 1)
    FIELD(IRQ_STATUS_REG, POLL_EXP_INT_FLD, 13, 1)
    FIELD(IRQ_STATUS_REG, INDRD_SRAM_FULL_FLD, 12, 1)
    FIELD(IRQ_STATUS_REG, RX_FIFO_FULL_FLD, 11, 1)
    FIELD(IRQ_STATUS_REG, RX_FIFO_NOT_EMPTY_FLD, 10, 1)
    FIELD(IRQ_STATUS_REG, TX_FIFO_FULL_FLD, 9, 1)
    FIELD(IRQ_STATUS_REG, TX_FIFO_NOT_FULL_FLD, 8, 1)
    FIELD(IRQ_STATUS_REG, RECV_OVERFLOW_FLD, 7, 1)
    FIELD(IRQ_STATUS_REG, INDIRECT_XFER_LEVEL_BREACH_FLD, 6, 1)
    FIELD(IRQ_STATUS_REG, ILLEGAL_ACCESS_DET_FLD, 5, 1)
    FIELD(IRQ_STATUS_REG, PROT_WR_ATTEMPT_FLD, 4, 1)
    FIELD(IRQ_STATUS_REG, INDIRECT_TRANSFER_REJECT_FLD, 3, 1)
    FIELD(IRQ_STATUS_REG, INDIRECT_OP_DONE_FLD, 2, 1)
    FIELD(IRQ_STATUS_REG, UNDERFLOW_DET_FLD, 1, 1)
    FIELD(IRQ_STATUS_REG, MODE_M_FAIL_FLD, 0, 1)
REG32(IRQ_MASK_REG, 0x44)
    FIELD(IRQ_MASK_REG, IRQ_MASK_RESV_FLD, 20, 12)
    FIELD(IRQ_MASK_REG, ECC_FAIL_MASK_FLD, 19, 1)
    FIELD(IRQ_MASK_REG, TX_CRC_CHUNK_BRK_MASK_FLD, 18, 1)
    FIELD(IRQ_MASK_REG, RX_CRC_DATA_VAL_MASK_FLD, 17, 1)
    FIELD(IRQ_MASK_REG, RX_CRC_DATA_ERR_MASK_FLD, 16, 1)
    FIELD(IRQ_MASK_REG, IRQ_MASK_RESV1_FLD, 15, 1)
    FIELD(IRQ_MASK_REG, STIG_REQ_MASK_FLD, 14, 1)
    FIELD(IRQ_MASK_REG, POLL_EXP_INT_MASK_FLD, 13, 1)
    FIELD(IRQ_MASK_REG, INDRD_SRAM_FULL_MASK_FLD, 12, 1)
    FIELD(IRQ_MASK_REG, RX_FIFO_FULL_MASK_FLD, 11, 1)
    FIELD(IRQ_MASK_REG, RX_FIFO_NOT_EMPTY_MASK_FLD, 10, 1)
    FIELD(IRQ_MASK_REG, TX_FIFO_FULL_MASK_FLD, 9, 1)
    FIELD(IRQ_MASK_REG, TX_FIFO_NOT_FULL_MASK_FLD, 8, 1)
    FIELD(IRQ_MASK_REG, RECV_OVERFLOW_MASK_FLD, 7, 1)
    FIELD(IRQ_MASK_REG, INDIRECT_XFER_LEVEL_BREACH_MASK_FLD, 6, 1)
    FIELD(IRQ_MASK_REG, ILLEGAL_ACCESS_DET_MASK_FLD, 5, 1)
    FIELD(IRQ_MASK_REG, PROT_WR_ATTEMPT_MASK_FLD, 4, 1)
    FIELD(IRQ_MASK_REG, INDIRECT_TRANSFER_REJECT_MASK_FLD, 3, 1)
    FIELD(IRQ_MASK_REG, INDIRECT_OP_DONE_MASK_FLD, 2, 1)
    FIELD(IRQ_MASK_REG, UNDERFLOW_DET_MASK_FLD, 1, 1)
    FIELD(IRQ_MASK_REG, MODE_M_FAIL_MASK_FLD, 0, 1)
REG32(LOWER_WR_PROT_REG, 0x50)
REG32(UPPER_WR_PROT_REG, 0x54)
REG32(WR_PROT_CTRL_REG, 0x58)
    FIELD(WR_PROT_CTRL_REG, WR_PROT_CTRL_RESV_FLD, 2, 30)
    FIELD(WR_PROT_CTRL_REG, ENB_FLD, 1, 1)
    FIELD(WR_PROT_CTRL_REG, INV_FLD, 0, 1)
REG32(INDIRECT_READ_XFER_CTRL_REG, 0x60)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, INDIR_RD_XFER_RESV_FLD, 8, 24)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, NUM_IND_OPS_DONE_FLD, 6, 2)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, IND_OPS_DONE_STATUS_FLD, 5, 1)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, RD_QUEUED_FLD, 4, 1)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, SRAM_FULL_FLD, 3, 1)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, RD_STATUS_FLD, 2, 1)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, CANCEL_FLD, 1, 1)
    FIELD(INDIRECT_READ_XFER_CTRL_REG, START_FLD, 0, 1)
REG32(INDIRECT_READ_XFER_WATERMARK_REG, 0x64)
REG32(INDIRECT_READ_XFER_START_REG, 0x68)
REG32(INDIRECT_READ_XFER_NUM_BYTES_REG, 0x6c)
REG32(INDIRECT_WRITE_XFER_CTRL_REG, 0x70)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, INDIR_WR_XFER_RESV2_FLD, 8, 24)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, NUM_IND_OPS_DONE_FLD, 6, 2)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, IND_OPS_DONE_STATUS_FLD, 5, 1)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, WR_QUEUED_FLD, 4, 1)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, INDIR_WR_XFER_RESV1_FLD, 3, 1)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, WR_STATUS_FLD, 2, 1)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, CANCEL_FLD, 1, 1)
    FIELD(INDIRECT_WRITE_XFER_CTRL_REG, START_FLD, 0, 1)
REG32(INDIRECT_WRITE_XFER_WATERMARK_REG, 0x74)
REG32(INDIRECT_WRITE_XFER_START_REG, 0x78)
REG32(INDIRECT_WRITE_XFER_NUM_BYTES_REG, 0x7c)
REG32(INDIRECT_TRIGGER_ADDR_RANGE_REG, 0x80)
    FIELD(INDIRECT_TRIGGER_ADDR_RANGE_REG, IND_RANGE_RESV1_FLD, 4, 28)
    FIELD(INDIRECT_TRIGGER_ADDR_RANGE_REG, IND_RANGE_WIDTH_FLD, 0, 4)
REG32(FLASH_COMMAND_CTRL_MEM_REG, 0x8c)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, FLASH_COMMAND_CTRL_MEM_RESV1_FLD, 29, 3)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, MEM_BANK_ADDR_FLD, 20, 9)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, FLASH_COMMAND_CTRL_MEM_RESV2_FLD, 19, 1)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, NB_OF_STIG_READ_BYTES_FLD, 16, 3)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, MEM_BANK_READ_DATA_FLD, 8, 8)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, FLASH_COMMAND_CTRL_MEM_RESV3_FLD, 2, 6)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, MEM_BANK_REQ_IN_PROGRESS_FLD, 1, 1)
    FIELD(FLASH_COMMAND_CTRL_MEM_REG, TRIGGER_MEM_BANK_REQ_FLD, 0, 1)
REG32(FLASH_CMD_CTRL_REG, 0x90)
    FIELD(FLASH_CMD_CTRL_REG, CMD_OPCODE_FLD, 24, 8)
    FIELD(FLASH_CMD_CTRL_REG, ENB_READ_DATA_FLD, 23, 1)
    FIELD(FLASH_CMD_CTRL_REG, NUM_RD_DATA_BYTES_FLD, 20, 3)
    FIELD(FLASH_CMD_CTRL_REG, ENB_COMD_ADDR_FLD, 19, 1)
    FIELD(FLASH_CMD_CTRL_REG, ENB_MODE_BIT_FLD, 18, 1)
    FIELD(FLASH_CMD_CTRL_REG, NUM_ADDR_BYTES_FLD, 16, 2)
    FIELD(FLASH_CMD_CTRL_REG, ENB_WRITE_DATA_FLD, 15, 1)
    FIELD(FLASH_CMD_CTRL_REG, NUM_WR_DATA_BYTES_FLD, 12, 3)
    FIELD(FLASH_CMD_CTRL_REG, NUM_DUMMY_CYCLES_FLD, 7, 5)
    FIELD(FLASH_CMD_CTRL_REG, FLASH_CMD_CTRL_RESV1_FLD, 3, 4)
    FIELD(FLASH_CMD_CTRL_REG, STIG_MEM_BANK_EN_FLD, 2, 1)
    FIELD(FLASH_CMD_CTRL_REG, CMD_EXEC_STATUS_FLD, 1, 1)
    FIELD(FLASH_CMD_CTRL_REG, CMD_EXEC_FLD, 0, 1)
REG32(FLASH_CMD_ADDR_REG, 0x94)
REG32(FLASH_RD_DATA_LOWER_REG, 0xa0)
REG32(FLASH_RD_DATA_UPPER_REG, 0xa4)
REG32(FLASH_WR_DATA_LOWER_REG, 0xa8)
REG32(FLASH_WR_DATA_UPPER_REG, 0xac)
REG32(POLLING_FLASH_STATUS_REG, 0xb0)
    FIELD(POLLING_FLASH_STATUS_REG, DEVICE_STATUS_RSVD_FLD2, 21, 11)
    FIELD(POLLING_FLASH_STATUS_REG, DEVICE_STATUS_NB_DUMMY, 16, 5)
    FIELD(POLLING_FLASH_STATUS_REG, DEVICE_STATUS_RSVD_FLD1, 9, 7)
    FIELD(POLLING_FLASH_STATUS_REG, DEVICE_STATUS_VALID_FLD, 8, 1)
    FIELD(POLLING_FLASH_STATUS_REG, DEVICE_STATUS_FLD, 0, 8)
REG32(PHY_CONFIGURATION_REG, 0xb4)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RESYNC_FLD, 31, 1)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RESET_FLD, 30, 1)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RX_DLL_BYPASS_FLD, 29, 1)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RESV2_FLD, 23, 6)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_TX_DLL_DELAY_FLD, 16, 7)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RESV1_FLD, 7, 9)
    FIELD(PHY_CONFIGURATION_REG, PHY_CONFIG_RX_DLL_DELAY_FLD, 0, 7)
REG32(PHY_MASTER_CONTROL_REG, 0xb8)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_CONTROL_RESV3_FLD, 25, 7)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_LOCK_MODE_FLD, 24, 1)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_BYPASS_MODE_FLD, 23, 1)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_PHASE_DETECT_SELECTOR_FLD, 20, 3)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_CONTROL_RESV2_FLD, 19, 1)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_NB_INDICATIONS_FLD, 16, 3)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_CONTROL_RESV1_FLD, 7, 9)
    FIELD(PHY_MASTER_CONTROL_REG, PHY_MASTER_INITIAL_DELAY_FLD, 0, 7)
REG32(DLL_OBSERVABLE_LOWER_REG, 0xbc)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_DLL_LOCK_INC_FLD, 24, 8)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_DLL_LOCK_DEC_FLD, 16, 8)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_LOOPBACK_LOCK_FLD, 15, 1)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_LOCK_VALUE_FLD, 8, 7)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_UNLOCK_COUNTER_FLD, 3, 5)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_LOCK_MODE_FLD, 1, 2)
    FIELD(DLL_OBSERVABLE_LOWER_REG,
          DLL_OBSERVABLE_LOWER_DLL_LOCK_FLD, 0, 1)
REG32(DLL_OBSERVABLE_UPPER_REG, 0xc0)
    FIELD(DLL_OBSERVABLE_UPPER_REG,
          DLL_OBSERVABLE_UPPER_RESV2_FLD, 23, 9)
    FIELD(DLL_OBSERVABLE_UPPER_REG,
          DLL_OBSERVABLE_UPPER_TX_DECODER_OUTPUT_FLD, 16, 7)
    FIELD(DLL_OBSERVABLE_UPPER_REG,
          DLL_OBSERVABLE_UPPER_RESV1_FLD, 7, 9)
    FIELD(DLL_OBSERVABLE_UPPER_REG,
          DLL_OBSERVABLE__UPPER_RX_DECODER_OUTPUT_FLD, 0, 7)
REG32(OPCODE_EXT_LOWER_REG, 0xe0)
    FIELD(OPCODE_EXT_LOWER_REG, EXT_READ_OPCODE_FLD, 24, 8)
    FIELD(OPCODE_EXT_LOWER_REG, EXT_WRITE_OPCODE_FLD, 16, 8)
    FIELD(OPCODE_EXT_LOWER_REG, EXT_POLL_OPCODE_FLD, 8, 8)
    FIELD(OPCODE_EXT_LOWER_REG, EXT_STIG_OPCODE_FLD, 0, 8)
REG32(OPCODE_EXT_UPPER_REG, 0xe4)
    FIELD(OPCODE_EXT_UPPER_REG, WEL_OPCODE_FLD, 24, 8)
    FIELD(OPCODE_EXT_UPPER_REG, EXT_WEL_OPCODE_FLD, 16, 8)
    FIELD(OPCODE_EXT_UPPER_REG, OPCODE_EXT_UPPER_RESV1_FLD, 0, 16)
REG32(MODULE_ID_REG, 0xfc)
    FIELD(MODULE_ID_REG, FIX_PATCH_FLD, 24, 8)
    FIELD(MODULE_ID_REG, MODULE_ID_FLD, 8, 16)
    FIELD(MODULE_ID_REG, MODULE_ID_RESV_FLD, 2, 6)
    FIELD(MODULE_ID_REG, CONF_FLD, 0, 2)

#define RXFF_SZ 1024
#define TXFF_SZ 1024

#define MAX_RX_DEC_OUT 8

#define SZ_512MBIT (512 * 1024 * 1024)
#define SZ_1GBIT   (1024 * 1024 * 1024)
#define SZ_2GBIT   (2ULL * SZ_1GBIT)
#define SZ_4GBIT   (4ULL * SZ_1GBIT)

#define IS_IND_DMA_START(op) (op->done_bytes == 0)
/*
 * Bit field size of R_INDIRECT_WRITE_XFER_CTRL_REG_NUM_IND_OPS_DONE_FLD
 * is 2 bits, which can record max of 3 indac operations.
 */
#define IND_OPS_DONE_MAX 3

typedef enum {
    WREN = 0x6,
} FlashCMD;

static unsigned int ospi_stig_addr_len(XlnxVersalOspi *s)
{
    /* Num address bytes is NUM_ADDR_BYTES_FLD + 1 */
    return ARRAY_FIELD_EX32(s->regs,
                            FLASH_CMD_CTRL_REG, NUM_ADDR_BYTES_FLD) + 1;
}

static unsigned int ospi_stig_wr_data_len(XlnxVersalOspi *s)
{
    /* Num write data bytes is NUM_WR_DATA_BYTES_FLD + 1 */
    return ARRAY_FIELD_EX32(s->regs,
                            FLASH_CMD_CTRL_REG, NUM_WR_DATA_BYTES_FLD) + 1;
}

static unsigned int ospi_stig_rd_data_len(XlnxVersalOspi *s)
{
    /* Num read data bytes is NUM_RD_DATA_BYTES_FLD + 1 */
    return ARRAY_FIELD_EX32(s->regs,
                            FLASH_CMD_CTRL_REG, NUM_RD_DATA_BYTES_FLD) + 1;
}

/*
 * Status bits in R_IRQ_STATUS_REG are set when the event occurs and the
 * interrupt is enabled in the mask register ([1] Section 2.3.17)
 */
static void set_irq(XlnxVersalOspi *s, uint32_t set_mask)
{
    s->regs[R_IRQ_STATUS_REG] |= s->regs[R_IRQ_MASK_REG] & set_mask;
}

static void ospi_update_irq_line(XlnxVersalOspi *s)
{
    qemu_set_irq(s->irq, !!(s->regs[R_IRQ_STATUS_REG] &
                            s->regs[R_IRQ_MASK_REG]));
}

/*
 * TI's controller (property "ti-k3"; TRM SPRUJ52E 12.3.2, register sheets
 * 122/123 "OSPI_FLASH_CFG_*"):
 * - SRAM: 256 locations of 4 bytes (SRAM_PARTITION_CFG ADDR resets to 80h,
 *   "half of the SRAM"; TI's dtb cdns,fifo-depth 256, fifo-width 4). The
 *   indirect read partition is ADDR locations, the write partition the
 *   rest; SRAM_FILL counts SRAM locations (TI's Linux multiplies it by
 *   fifo-width), a partly filled last location counting as one.
 * - Watermarks: the read watermark (bytes, 0 = off) raises
 *   INDIRECT_XFER_LEVEL_BREACH when the read partition's fill reaches it;
 *   the write watermark (all ones = off) when the write partition's fill
 *   falls below it.
 * - Mode bits (DEV_INSTR_RD_CONFIG MODE_BIT_ENABLE for reads,
 *   FLASH_CMD_CTRL ENB_MODE_BIT for STIG): MODE_BIT_CONFIG MODE is sent
 *   after the address (12.3.2.3.11.1).
 * - XIP (CONFIG ENTER_XIP_MODE / ENTER_XIP_MODE_IMM, 12.3.2.4.5-7): in XIP
 *   the read opcode is not sent; ENTER_XIP_MODE takes effect after the next
 *   read (the one that sends the XIP mode bits), _IMM at once; clearing
 *   both leaves XIP after the next read. QEMU's flash models have no XIP
 *   state, so a guest using XIP needs a flash model that has one.
 * - Auto HW polling (12.3.2.3.4, WRITE_COMPLETION_CTRL, POLLING_FLASH_
 *   STATUS, NO_OF_POLLS_BEF_EXP): after every program operation of the
 *   direct and indirect controllers, unless DISABLE_POLLING, the poll
 *   opcode (with OPCODE_EXT_LOWER's poll extension in dual-byte opcode
 *   mode and DEVICE_STATUS_NB_DUMMY dummy cycles) is sent and the status
 *   byte read until POLLING_BIT_INDEX equals POLLING_POLARITY POLL_COUNT
 *   times in a row; with ENABLE_POLLING_EXP, NO_OF_POLLS_BEF_EXP polls
 *   without that end it with POLL_EXP_INT. The last status byte goes to
 *   DEVICE_STATUS with DEVICE_STATUS_VALID.
 * - STIG_REQ_INT when a STIG command has completed ("ready for another
 *   STIG request").
 * - The WEL instruction is OPCODE_EXT_UPPER WEL_OPCODE (reset 06h).
 * - AHB error responses: a direct write into the write-protected region
 *   (WR_PROT_CTRL ENB, "An AHB error response is generated and an interrupt
 *   source triggered") and any access with neither the direct nor the
 *   indirect controller taking it (CONFIG ENB_DIR_ACC_CTLR: "all AHB
 *   requested are completed with an error response").
 * - CONFIG WR_PROT_FLASH drives the flash's WP# (GPIO out "wp-out", low
 *   while the bit is 1).
 *
 * The functions in virtual time ("ospi_ti_*"):
 * - The read partition is ADDR + 1 locations (12.3.2.3.10.5: the bank of
 *   holding registers is "an extra location"), the write partition
 *   256 - ADDR; SRAM_FILL shows the low 8 bits of each level (the note in
 *   12.3.2.3.10.5: a level of 256 reads 0).
 * - Indirect reads: the flash side fills the SRAM up to the partition
 *   (back pressure: SRAM_FULL, INDRD_SRAM_FULL), goes on to the queued
 *   read when the first one's last byte is in the SRAM, and raises the
 *   level-breach interrupt at the watermark and, with a watermark > 0,
 *   at the final byte (12.3.2.3.10.1). The bus side counts each queued
 *   read's bytes on its own (12.3.2.3.10.3), so the zero-padded last word
 *   of one read never takes bytes of the next. A third start while two
 *   are in storage raises INDIRECT_READ_REJECT.
 * - Indirect writes (12.3.2.3.10.2): the SRAM takes the bus's words; a
 *   write burst (WEL, page program) starts when it holds a page or all
 *   remaining bytes of the transfer; what the SRAM holds is then written,
 *   one burst up to each page boundary;
 *   extra bytes of the last word are discarded; two writes queue; the
 *   level-breach interrupt when the level falls below the write
 *   watermark; INDIRECT_OP_DONE and IND_OPS_DONE_STATUS when the last
 *   burst's polling phase is over.
 * - Auto HW polling (12.3.2.3.4) is a phase in virtual time: polls that
 *   find the flash ready follow each other at once (a flash model that is
 *   never busy ends the phase within the access, as before); a poll that
 *   finds it busy is repeated after the poll's duration on the SPI lines
 *   (opcode, dummy and status clocks at the baud rate, the chip-select
 *   cycle of DEV_DELAY D_INIT, D_AFTER and D_NSS plus POLL_REP_DELAY
 *   reference clocks). CONFIG IDLE reads 0 in the phase.
 *   NO_OF_POLLS_BEF_EXP polls without POLL_COUNT matching ones in a row
 *   end it with POLL_EXP_INT (with
 *   ENABLE_POLLING_EXP). A STIG request in the phase sends its opcode only
 *   (12.3.2.3.11.1: for a program-suspend command). The bursts of the
 *   indirect controllers wait for the end of the phase; an access the
 *   hardware would hold with wait states (a direct access, a word for a
 *   full write partition, a read of an empty read partition) is served at
 *   once, since a QEMU bus access cannot wait for virtual time.
 * - DMA peripheral requests (CONFIG ENB_DMA_IF, DMA_PERIPH_CONFIG, the
 *   watermark registers' "before a DMA peripheral access is permitted"):
 *   GPIO outputs "dma-req" 0 (single) and 1 (burst), levels; see
 *   ospi_ti_update_dma(). Not wired on the J784S4 (TRM 12.3.1.1.2: "DMA
 *   for INDAC is not supported for OSPI0"; the appendix lists no DMA
 *   event for either instance).
 * - Legacy SPI mode (CONFIG ENB_LEGACY_IP_MODE; 12.3.2.4.4): a write to
 *   the data interface pushes its bytes into the small TX FIFO, a read
 *   pops the small RX FIFO; the serialiser sends one byte per 8 SPI
 *   clocks of virtual time with the chip select active and stores the
 *   byte received with it; the chip select goes inactive when the TX FIFO
 *   has run empty. DEV_DELAY shapes it: D_INIT before the first bit,
 *   D_AFTER more before the chip select goes inactive, D_NSS (same device)
 *   or D_BTWN (another device) before the next activation. TX/RX_THRESH
 *   and the four FIFO interrupts, RECV_OVERFLOW when a byte arrives for a
 *   full RX FIFO.
 * - MODE_M_FAIL: GPIO input "ss-in" (n_ss_in) low while the controller is
 *   enabled sets it and clears ENB_SPI (sheet IRQ_STATUS[0]). ECC_FAIL:
 *   GPIO input "ecc-fail" low (12.3.2.3.15). Neither is driven on the
 *   J784S4 machines (no n_ss_in pin in Table 12-211; QEMU's flash models
 *   have no ECC pin).
 * - CONFIG RESET_PIN / RESET_CFG / HOLD_PIN: GPIO outputs "reset-out" and
 *   "hold-out" (12.3.2.3.5: "active low"). "reset-out" has four lines, one
 *   per device (12.3.2.3.13); RESET_PIN drives the one PERIPH_SEL_DEC and
 *   PERIPH_CS_LINES select: without the decoder the lowest 0 bit of
 *   PERIPH_CS_LINES (as for the chip selects), with it the field's value
 *   (0-3; 4-15 drive none). With RESET_CFG 0 the reset is on DQ3
 *   (12.3.2.3.13): GPIO outputs "reset-dq3", four lines chosen the same
 *   way, the dedicated "reset-out" lines then stay high.
 * - The RDSR poll of the auto-polling phase (POLLING_BIT_INDEX 0 at
 *   POLLING_POLARITY 0) waits for WEL (status bit 1) to read 0 as well as
 *   WIP (12.3.2.3.13).
 * - HOLD (12.3.2.3.13): a STIG command requested while CONFIG HOLD_PIN is
 *   1 waits with CMD_EXEC and CMD_EXEC_STATUS 1 and CONFIG IDLE 0, and runs
 *   (data, STIG_REQ_INT) when HOLD_PIN is cleared.
 *   While CONFIG HOLD_PIN is 1 the bursts of the
 *   indirect controllers wait (a transfer started with HOLD set is held
 *   right after it starts) and CONFIG IDLE reads 0 while one is held;
 *   clearing HOLD_PIN resumes them. With nothing to hold IDLE stays 1. As
 *   in the auto-polling phase, a direct access is served at once (a QEMU
 *   bus access cannot wait).
 *
 * HW-VERIFY(ospi-hold): a STIG command triggered while HOLD_PIN is 1 waits
 * whole (nothing sent, CMD_EXEC_STATUS 1, no STIG_REQ_INT) and runs when
 * HOLD_PIN is cleared; TI: TRM 12.3.2.3.13 says a HOLD set before a transfer
 * begins holds it right after it starts and clearing HOLD_PIN resumes it,
 * without naming STIG or the point it stops at; check: on a board set CONFIG
 * (0x47040000) bit 4, write FLASH_CMD_CTRL (0x47040090) 0x9fa00001 (read ID),
 * read 0x47040090 bit 1 and CONFIG bit 31, clear bit 4 and read
 * FLASH_RD_DATA_LOWER (0x470400a0)
 *
 * HW-VERIFY(mmc): with PERIPH_SEL_DEC 1, RESET_PIN drives reset output n for PERIPH_CS_LINES n (0-3) and none for 4-15, and with PERIPH_SEL_DEC 0 the output of the lowest 0 bit of PERIPH_CS_LINES (none for 1111b); TI: TRM 12.3.2.3.13 says only that the choice "is made based on" PERIPH_SEL_DEC and PERIPH_CS_LINES, no mapping; check: on a board with a scope on OSPI0_RESET_OUT0 and OSPI0_RESET_OUT1 (0x47040000 CONFIG bits 5 and 6 set), write PERIPH_CS_LINES (bits 13-10) 1110b, 1101b and, with bit 9 set, 0 and 1, and see which pin goes low
 * - Data integrity (12.3.2.3.15): with CONFIG CRC_ENABLE the address CRC
 *   (the XOR of the address bytes) follows the address of the indirect and
 *   direct reads and writes, in place of the mode bits where those are on;
 *   a STIG command sends it in place of its mode bits (ENB_MODE_BIT,
 *   12.3.2.3.11.1). Writes send a TX CRC byte (the XOR of the chunk) after
 *   each data chunk of MODE_BIT_CONFIG CHUNK_SIZE; a write burst ending
 *   inside a chunk raises TX_CRC_CHUNK_BRK. Indirect reads take two RX CRC
 *   bytes from the flash after each chunk into MODE_BIT_CONFIG
 *   RX_CRC_DATA_LOW / RX_CRC_DATA_UP, raise RX_CRC_DATA_VAL, and
 *   RX_CRC_DATA_ERR when they differ from the controller's own CRC (the
 *   second byte compared with its inverse under CRC_OUT_ENABLE). Direct
 *   reads send the address CRC but check no data CRC. The CRC is applied in
 *   any protocol (TI: for octal DDR only, CONFIG says software clears it
 *   otherwise); QEMU's flashes send no CRC and take the CRC bytes as data.
 *
 * HW-VERIFY(ospi-crc): CHUNK_SIZE n is a chunk of 4 << n bytes (reset 2:
 * 16 bytes), the TX CRC is one byte, the address CRC goes in place of the
 * read mode bits, and without CRC_OUT_ENABLE both RX CRC bytes must equal
 * the CRC; TI: sheets 121/122 MODE_BIT_CONFIG give CHUNK_SIZE no encoding
 * ("size of chunk"), TRM 12.3.2.3.15 says "TX data CRC byte" and "RX data
 * CRC byte" while the register keeps two, P85's STIG text puts it in
 * place of the mode bits; check: on a board with an MX25UW51245G set CR2
 * 0x500 ECS and CONFIG bit 29, read 64 bytes indirectly with CHUNK_SIZE 0-3
 * and see which values raise IRQ_STATUS bit 17 without bit 16
 *
 * Not modelled (no source of the event in QEMU): UNDERFLOW_DET (the
 * model's write bursts start only when their
 * data is in the SRAM), ILLEGAL_ACCESS_DET (QEMU's bus has no wrapping
 * bursts or SPLIT/RETRY), and the timing fields beyond the uses above
 * (DEV_DELAY shapes the auto-poll period and legacy mode only; the
 * controllers' transfers take no virtual time).
 *
 * HW-VERIFY(mmc): the small TX and RX FIFOs of legacy SPI mode hold 16 bytes each; TI: TRM 12.3.2.4.4 "of limited depth", sheets 121/122 TX_THRESH/RX_THRESH LEVEL are 5 bits wide, no depth given; check: on a board set CONFIG ENB_LEGACY_IP_MODE (0x47040000 bit 8) with IRQ_MASK bit 9 set, write bytes to the data region 0x5_0000_0000 without pause and count them until IRQ_STATUS (0x47040040) bit 9 TX_FIFO_FULL sets
 * HW-VERIFY(mmc): the DMA peripheral requests: a burst request while the read partition holds at least 2**NUM_BURST_REQ_BYTES bytes and the level is at or above the read watermark (or the transfer's last bytes are in the SRAM), a single request for less; for writes while the level is at or below the write watermark and the transfer still takes a burst (or a single) that fits; TI: sheets 121/122 DMA_PERIPH_CONFIG and the two watermark registers give the fields only, TRM 12.3.1.1.2 says DMA for INDAC is not supported for OSPI0; check: not observable on this SoC (no DMA event in the interrupt appendix); on a SoC with the request wired, trace it during an indirect read
 * HW-VERIFY(ospi-dev-delay): in legacy SPI mode the first bit comes D_INIT reference clocks after the chip select activates, the chip select goes inactive D_AFTER reference clocks after the model's one idle byte time past the last byte, and the next activation waits D_NSS (same device) or D_BTWN (another device) reference clocks; D_NSS 0 gives no gap (TI's one-SCLK minimum is not a separate delay in the model); TI: sheets 121/122 DEV_DELAY field descriptions only, no timing diagram for legacy mode; check: with a scope on OSPI0_CSn0/CSn1 and CLK in legacy mode (0x47040000 bit 8) write DEV_DELAY (0x4704000C) 0x40800000, then 0x00002010, send one word each to CS0 and CS1 and time CS high and CS-to-first-edge
 * HW-VERIFY(mmc): the poll opcodes of the auto-polling phase follow each other with a period of 16 SPI clocks plus the dummy clocks, one more SPI clock and (D_INIT + D_AFTER + D_NSS + POLL_REP_DELAY) reference clocks, and NO_OF_POLLS_BEF_EXP counts every poll of the phase; TI: TRM 12.3.2.3.4 and 12.3.2.4.2 step 6 name the fields, no timing diagram; check: scope the flash's chip select after a direct write with POLL_REP_DELAY 0 and FFh; or with POLLING_POLARITY set so that no poll matches, ENABLE_POLLING_EXP and NO_OF_POLLS_BEF_EXP 10, 100, 1000, time from a direct write until IRQ_STATUS (0x47040040) bit 13 sets
 * HW-VERIFY(mmc): POLLING_FLASH_STATUS DEVICE_STATUS_VALID stays 1 with the last polled status after the polling phase has ended, and INDIRECT_OP_DONE of an indirect write waits for the end of its last burst's polling phase; TI: the sheet sets the bit when bits 7:0 hold a valid value, TRM 12.3.2.3.11.1 ties it to an active auto-polling phase (two readings), the completion time is not stated; check: after a direct write on a board read 0x470400B0 once CONFIG IDLE is 1 again: bit 8 still set means the model is right
 * HW-VERIFY(mmc): a STIG request in the auto-polling phase sends the opcode at once, leaves CMD_EXEC_STATUS 0 and raises STIG_REQ_INT; TI: TRM 12.3.2.3.11.1: during the phase the command execution status does not change and the rest of the transfer logic is off; check: with a slow page program on a board trigger a STIG program-suspend (75h) while CONFIG IDLE is 0 and read FLASH_CMD_CTRL bit 1 and IRQ_STATUS bit 14
 * HW-VERIFY(mmc): when the polls of the auto-polling phase expire (POLL_EXP_INT) the phase ends and the controller goes on as after a completed write; TI: sheet IRQ_STATUS[13] sets when the programmed number of polls has run out, nothing on what follows; check: on a board set POLLING_POLARITY so that the poll never matches, NO_OF_POLLS_BEF_EXP 5, do a direct write and read CONFIG IDLE and a direct read afterwards
 * HW-VERIFY(mmc): HOLD_PIN 1 holds an indirect transfer between its bursts and CONFIG IDLE reads 0 while an indirect transfer is held, including one waiting for data in the SRAM; TI: TRM 12.3.2.3.13 takes a non-IDLE SPI state as proof that the transfer is suspended, the point of suspension is not stated; check: on a board start an indirect read of 64 KiB on OSPI0, set CONFIG (0x47040000) bit 4, read bit 31 and SRAM_FILL (0x4704002C) twice 1 ms apart, then clear bit 4 and read INDIRECT_READ_XFER_CTRL (0x47040060) bit 5
 * HW-VERIFY(mmc): CONFIG RESET_PIN 1 drives the reset output low only with RESET_CFG 1 (dedicated pin), HOLD_PIN 1 drives HOLD# low; TI: sheet CONFIG[6:4] "Set to drive the RESET pin", TRM 12.3.2.3.5 "active low"; with RESET_CFG 0 the reset is on DQ3, which the byte-wide SSI bus cannot show: GPIO outputs "reset-dq3", chosen as "reset-out"; check: scope MCU_OSPI0_RESET_OUT0 and DQ3 while writing CONFIG 0x60 and 0x20
 */
#define TI_SRAM_LOCS 256
#define TI_SRAM_LOC_BYTES 4
#define TI_LEGACY_FIFO 16
/* virtual time between two polls of a long busy phase is at most this */
#define TI_POLL_MAX_GAP_NS 100000

static void ospi_ti_kick(XlnxVersalOspi *s);

static unsigned int ospi_rd_sram_cap(XlnxVersalOspi *s)
{
    unsigned int loc;

    if (!s->ti_k3) {
        return RXFF_SZ;
    }
    /* ADDR locations and the bank of holding registers (12.3.2.3.10.5) */
    loc = ARRAY_FIELD_EX32(s->regs, SRAM_PARTITION_CFG_REG, ADDR_FLD) + 1;
    return MIN(loc * TI_SRAM_LOC_BYTES, RXFF_SZ);
}

static unsigned int ospi_wr_sram_cap(XlnxVersalOspi *s)
{
    unsigned int loc;

    if (!s->ti_k3) {
        return TXFF_SZ;
    }
    loc = ARRAY_FIELD_EX32(s->regs, SRAM_PARTITION_CFG_REG, ADDR_FLD);
    return (TI_SRAM_LOCS - loc) * TI_SRAM_LOC_BYTES;
}

static unsigned int ospi_rd_sram_free(XlnxVersalOspi *s)
{
    unsigned int cap = ospi_rd_sram_cap(s);
    unsigned int used = fifo8_num_used(&s->rx_sram);

    return used < cap ? MIN(cap - used, fifo8_num_free(&s->rx_sram)) : 0;
}

static void ospi_update_wp_pin(XlnxVersalOspi *s)
{
    if (s->ti_k3) {
        qemu_set_irq(s->wp_out,
                     !ARRAY_FIELD_EX32(s->regs, CONFIG_REG, WR_PROT_FLASH_FLD));
    }
}

static uint8_t ospi_get_wr_opcode(XlnxVersalOspi *s)
{
    return ARRAY_FIELD_EX32(s->regs,
                            DEV_INSTR_WR_CONFIG_REG, WR_OPCODE_FLD);
}

static uint8_t ospi_get_rd_opcode(XlnxVersalOspi *s)
{
    return ARRAY_FIELD_EX32(s->regs,
                            DEV_INSTR_RD_CONFIG_REG, RD_OPCODE_NON_XIP_FLD);
}

/*
 * DTR protocol with dual-byte opcodes (CONFIG bits 24 and 30), as TI's
 * U-Boot sets them for an 8D-8D-8D flash (cadence_qspi_enable_dtr()): each
 * instruction is its opcode and then an extension byte, from
 * OPCODE_EXT_LOWER (read, write, STIG) or OPCODE_EXT_UPPER (WEL). The SSI
 * bus carries bytes, so the 8D address, dummy and data phases go out as
 * the same bytes as in STR, and the flash model takes them so. Only with
 * the "dual-opcode" property (TI); without it the extension is never sent.
 */
static bool ospi_dual_opcode(XlnxVersalOspi *s)
{
    return s->dual_opcode &&
           ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENABLE_DTR_PROTOCOL_FLD) &&
           ARRAY_FIELD_EX32(s->regs, CONFIG_REG, DUAL_BYTE_OPCODE_EN_FLD);
}

static void ospi_tx_fifo_push_opcode(XlnxVersalOspi *s, uint8_t opcode,
                                     uint8_t ext)
{
    fifo8_push(&s->tx_fifo, opcode);
    if (ospi_dual_opcode(s)) {
        fifo8_push(&s->tx_fifo, ext);
    }
}

#define OSPI_EXT(fld) ARRAY_FIELD_EX32(s->regs, OPCODE_EXT_LOWER_REG, fld)

static uint32_t ospi_get_num_addr_bytes(XlnxVersalOspi *s)
{
    /* Num address bytes is NUM_ADDR_BYTES_FLD + 1 */
    return ARRAY_FIELD_EX32(s->regs,
                            DEV_SIZE_CONFIG_REG, NUM_ADDR_BYTES_FLD) + 1;
}

static void ospi_stig_membank_req(XlnxVersalOspi *s)
{
    int idx = ARRAY_FIELD_EX32(s->regs,
                               FLASH_COMMAND_CTRL_MEM_REG, MEM_BANK_ADDR_FLD);

    ARRAY_FIELD_DP32(s->regs, FLASH_COMMAND_CTRL_MEM_REG,
                     MEM_BANK_READ_DATA_FLD, s->stig_membank[idx]);
}

static int ospi_stig_membank_rd_bytes(XlnxVersalOspi *s)
{
    int rd_data_fld = ARRAY_FIELD_EX32(s->regs, FLASH_COMMAND_CTRL_MEM_REG,
                                       NB_OF_STIG_READ_BYTES_FLD);
    static const int sizes[6] = { 16, 32, 64, 128, 256, 512 };
    /*
     * 6 and 7 are taken as 512, the bank's size (TI: "ranging from 16 to
     * 512"); they gave 0 bytes and an index before the bank.
     */
    return (rd_data_fld < 6) ? sizes[rd_data_fld] : 512;
}

static uint32_t ospi_get_page_sz(XlnxVersalOspi *s)
{
    return ARRAY_FIELD_EX32(s->regs,
                            DEV_SIZE_CONFIG_REG, BYTES_PER_DEVICE_PAGE_FLD);
}

static bool ospi_ind_rd_watermark_enabled(XlnxVersalOspi *s)
{
    return s->regs[R_INDIRECT_READ_XFER_WATERMARK_REG];
}

static void ind_op_advance(IndOp *op, unsigned int len)
{
    op->done_bytes += len;
    assert(op->done_bytes <= op->num_bytes);
    if (op->done_bytes == op->num_bytes) {
        op->completed = true;
    }
}

static uint32_t ind_op_next_byte(IndOp *op)
{
    return op->flash_addr + op->done_bytes;
}

static uint32_t ind_op_end_byte(IndOp *op)
{
    return op->flash_addr + op->num_bytes;
}

static void ospi_ind_op_next(IndOp *op)
{
    op[0] = op[1];
    op[1].completed = true;
}

static void ind_op_setup(IndOp *op, uint32_t flash_addr, uint32_t num_bytes)
{
    if (num_bytes & 0x3) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI indirect op num bytes not word aligned\n");
    }
    op->flash_addr = flash_addr;
    op->num_bytes = num_bytes;
    op->done_bytes = 0;
    op->completed = false;
}

static bool ospi_ind_op_completed(IndOp *op)
{
    return op->completed;
}

static bool ospi_ind_op_all_completed(XlnxVersalOspi *s)
{
    return s->rd_ind_op[0].completed && s->wr_ind_op[0].completed;
}

/* TI: CONFIG HOLD_PIN holds the indirect transfers (12.3.2.3.13) */
static bool ospi_ti_hold(XlnxVersalOspi *s)
{
    return s->ti_k3 && ARRAY_FIELD_EX32(s->regs, CONFIG_REG, HOLD_PIN_FLD);
}

static void ospi_ind_op_cancel(IndOp *op)
{
    op[0].completed = true;
    op[1].completed = true;
}

static bool ospi_ind_op_add(IndOp *op, Fifo8 *fifo,
                            uint32_t flash_addr, uint32_t num_bytes)
{
    /* Check if first indirect op has been completed */
    if (op->completed) {
        fifo8_reset(fifo);
        ind_op_setup(op, flash_addr, num_bytes);
        return false;
    }

    /* Check if second indirect op has been completed */
    op++;
    if (op->completed) {
        ind_op_setup(op, flash_addr, num_bytes);
        return false;
    }
    return true;
}

static void ospi_ind_op_queue_up_rd(XlnxVersalOspi *s)
{
    uint32_t num_bytes = s->regs[R_INDIRECT_READ_XFER_NUM_BYTES_REG];
    uint32_t flash_addr = s->regs[R_INDIRECT_READ_XFER_START_REG];
    bool failed;

    failed = ospi_ind_op_add(s->rd_ind_op, &s->rx_sram, flash_addr, num_bytes);
    /* If two already queued set rd reject interrupt */
    if (failed) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_TRANSFER_REJECT_FLD_MASK);
    }
}

static void ospi_ind_op_queue_up_wr(XlnxVersalOspi *s)
{
    uint32_t num_bytes = s->regs[R_INDIRECT_WRITE_XFER_NUM_BYTES_REG];
    uint32_t flash_addr = s->regs[R_INDIRECT_WRITE_XFER_START_REG];
    bool failed;

    failed = ospi_ind_op_add(s->wr_ind_op, &s->tx_sram, flash_addr, num_bytes);
    /* If two already queued set rd reject interrupt */
    if (failed) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_TRANSFER_REJECT_FLD_MASK);
    }
}

static uint64_t flash_sz(XlnxVersalOspi *s, unsigned int cs)
{
    /* Flash sizes in MB */
    static const uint64_t sizes[4] = { SZ_512MBIT / 8, SZ_1GBIT / 8,
                                       SZ_2GBIT / 8, SZ_4GBIT / 8 };
    uint32_t v = s->regs[R_DEV_SIZE_CONFIG_REG];

    v >>= cs * R_DEV_SIZE_CONFIG_REG_MEM_SIZE_ON_CS0_FLD_LENGTH;
    return sizes[FIELD_EX32(v, DEV_SIZE_CONFIG_REG, MEM_SIZE_ON_CS0_FLD)];
}

static unsigned int ospi_get_block_sz(XlnxVersalOspi *s)
{
    unsigned int block_fld = ARRAY_FIELD_EX32(s->regs,
                                              DEV_SIZE_CONFIG_REG,
                                              BYTES_PER_SUBSECTOR_FLD);
    return 1 << block_fld;
}

static unsigned int flash_blocks(XlnxVersalOspi *s, unsigned int cs)
{
    unsigned int b_sz = ospi_get_block_sz(s);
    unsigned int f_sz = flash_sz(s, cs);

    return f_sz / b_sz;
}

static int ospi_ahb_decoder_cs(XlnxVersalOspi *s, hwaddr addr)
{
    uint64_t end_addr = 0;
    int cs;

    for (cs = 0; cs < s->num_cs; cs++) {
        end_addr += flash_sz(s, cs);
        if (addr < end_addr) {
            break;
        }
    }

    if (cs == s->num_cs) {
        /* Address is out of range */
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI flash address does not fit in configuration\n");
        return -1;
    }
    return cs;
}

static void ospi_ahb_decoder_enable_cs(XlnxVersalOspi *s, hwaddr addr)
{
    int cs = ospi_ahb_decoder_cs(s, addr);

    if (cs >= 0) {
        for (int i = 0; i < s->num_cs; i++) {
            qemu_set_irq(s->cs_lines[i], cs != i);
        }
    }
}

static unsigned int single_cs(XlnxVersalOspi *s)
{
    unsigned int field = ARRAY_FIELD_EX32(s->regs,
                                          CONFIG_REG, PERIPH_CS_LINES_FLD);

    /*
     * Below one liner is a trick that finds the rightmost zero and makes sure
     * all other bits are turned to 1. It is a variant of the 'Isolate the
     * rightmost 0-bit' trick found below at the time of writing:
     *
     * https://emre.me/computer-science/bit-manipulation-tricks/
     *
     * 4'bXXX0 -> 4'b1110
     * 4'bXX01 -> 4'b1101
     * 4'bX011 -> 4'b1011
     * 4'b0111 -> 4'b0111
     * 4'b1111 -> 4'b1111
     */
    return (field | ~(field + 1)) & 0xf;
}

static void ospi_update_cs_lines(XlnxVersalOspi *s)
{
    unsigned int all_cs;
    int i;

    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, PERIPH_SEL_DEC_FLD)) {
        all_cs = ARRAY_FIELD_EX32(s->regs, CONFIG_REG, PERIPH_CS_LINES_FLD);
    } else {
        all_cs = single_cs(s);
    }

    for (i = 0; i < s->num_cs; i++) {
        bool cs = (all_cs >> i) & 1;

        qemu_set_irq(s->cs_lines[i], cs);
    }
}

static void ospi_dac_cs(XlnxVersalOspi *s, hwaddr addr)
{
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENABLE_AHB_DECODER_FLD)) {
        ospi_ahb_decoder_enable_cs(s, addr);
    } else {
        ospi_update_cs_lines(s);
    }
}

static void ospi_disable_cs(XlnxVersalOspi *s)
{
    int i;

    for (i = 0; i < s->num_cs; i++) {
        qemu_set_irq(s->cs_lines[i], 1);
    }
}

static void ospi_flush_txfifo(XlnxVersalOspi *s)
{
    while (!fifo8_is_empty(&s->tx_fifo)) {
        uint32_t tx_rx = fifo8_pop(&s->tx_fifo);

        tx_rx = ssi_transfer(s->spi, tx_rx);
        fifo8_push(&s->rx_fifo, tx_rx);
    }
}

static void ospi_tx_fifo_push_address_raw(XlnxVersalOspi *s,
                                          uint32_t flash_addr,
                                          unsigned int addr_bytes)
{
    /* Push write address */
    if (addr_bytes == 4) {
        fifo8_push(&s->tx_fifo, flash_addr >> 24);
    }
    if (addr_bytes >= 3) {
        fifo8_push(&s->tx_fifo, flash_addr >> 16);
    }
    if (addr_bytes >= 2) {
        fifo8_push(&s->tx_fifo, flash_addr >> 8);
    }
    fifo8_push(&s->tx_fifo, flash_addr);
}

static void ospi_tx_fifo_push_address(XlnxVersalOspi *s, uint32_t flash_addr)
{
    /* Push write address */
    int addr_bytes = ospi_get_num_addr_bytes(s);

    ospi_tx_fifo_push_address_raw(s, flash_addr, addr_bytes);
}


/* TI's data integrity (12.3.2.3.15; see the comment at the top) */
static bool ospi_crc_on(XlnxVersalOspi *s)
{
    return s->ti_k3 && ARRAY_FIELD_EX32(s->regs, CONFIG_REG, CRC_ENABLE_FLD);
}

static unsigned int ospi_crc_chunk(XlnxVersalOspi *s)
{
    return 4u << ARRAY_FIELD_EX32(s->regs, MODE_BIT_CONFIG_REG,
                                  CHUNK_SIZE_FLD);
}

static uint8_t ospi_addr_crc(uint32_t flash_addr, unsigned int addr_bytes)
{
    uint8_t crc = 0;
    unsigned int i;

    for (i = 0; i < addr_bytes && i < 4; i++) {
        crc ^= flash_addr >> (8 * i);
    }
    return crc;
}

/* a read or write's address CRC, which replaces its mode bits */
static bool ospi_tx_fifo_push_addr_crc(XlnxVersalOspi *s, uint32_t flash_addr)
{
    if (!ospi_crc_on(s)) {
        return false;
    }
    fifo8_push(&s->tx_fifo,
               ospi_addr_crc(flash_addr, ospi_get_num_addr_bytes(s)));
    return true;
}

/* the data CRC after a write chunk: one byte, the XOR of the chunk */
static void ospi_tx_crc_byte(XlnxVersalOspi *s, uint8_t b, uint8_t *crc,
                             unsigned int *n, bool to_fifo)
{
    *crc ^= b;
    if (++*n == ospi_crc_chunk(s)) {
        if (to_fifo) {
            fifo8_push(&s->tx_fifo, *crc);
        } else {
            ssi_transfer(s->spi, *crc);
        }
        *crc = 0;
        *n = 0;
    }
}

static void ospi_tx_crc_end(XlnxVersalOspi *s, unsigned int n)
{
    if (n) {
        set_irq(s, R_IRQ_STATUS_REG_TX_CRC_CHUNK_BRK_FLD_MASK);
    }
}

/* the two RX CRC bytes after a read chunk */
static void ospi_rx_crc_check(XlnxVersalOspi *s, uint8_t crc)
{
    uint8_t lo = ssi_transfer(s->spi, 0);
    uint8_t up = ssi_transfer(s->spi, 0);
    uint8_t want_up = ARRAY_FIELD_EX32(s->regs, MODE_BIT_CONFIG_REG,
                                       CRC_OUT_ENABLE_FLD) ? ~crc : crc;

    ARRAY_FIELD_DP32(s->regs, MODE_BIT_CONFIG_REG, RX_CRC_DATA_LOW_FLD, lo);
    ARRAY_FIELD_DP32(s->regs, MODE_BIT_CONFIG_REG, RX_CRC_DATA_UP_FLD, up);
    set_irq(s, R_IRQ_STATUS_REG_RX_CRC_DATA_VAL_FLD_MASK);
    if (lo != crc || up != want_up) {
        set_irq(s, R_IRQ_STATUS_REG_RX_CRC_DATA_ERR_FLD_MASK);
    }
}

/*
 * Dummy cycles. The SSI bus carries bytes, so the dummy phase is sent as
 * zero bytes: cycles times the number of lines the phase uses, over 8.
 * That is the convention of QEMU's m25p80, which counts its dummy bytes
 * from its own dummy-cycle setting times the width of the address phase
 * (numonyx_extract_cfg_dummy_bytes() and its siblings). The dummy phase
 * runs at the width of the address phase here as well; xfer_type is the
 * controller's 2-bit transfer type (0: 1 line, 1: 2, 2: 4, 3: 8).
 *
 * Only with the "dummy-cycles" property: off by default, because Versal's
 * default flash (mt35xu01g) is m25p80's generic manufacturer, which takes
 * no dummy bytes for its Fast Reads, so sending them would shift its data.
 */
static void ospi_tx_fifo_push_dummy(XlnxVersalOspi *s, unsigned int cycles,
                                    unsigned int xfer_type)
{
    unsigned int bits = cycles * (1 << xfer_type);
    unsigned int i;

    if (!s->dummy_cycles) {
        return;
    }

    if (bits % 8) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI %u dummy cycles on %u lines are not a whole "
                      "number of bytes; sending %u\n",
                      cycles, 1 << xfer_type, bits / 8);
    }
    for (i = 0; i < bits / 8; i++) {
        fifo8_push(&s->tx_fifo, 0);
    }
}

/*
 * The lanes of the read and write instructions' dummy phase: the address
 * phase's. TI (TRM SPRUJ52E 12.3.2.3.14 and Table 12-217): with
 * DEV_INSTR_RD_CONFIG INSTR_TYPE not 0 the address and data transfer types
 * of both instruction registers are don't-care and the opcode, address,
 * dummy and mode phases all run on INSTR_TYPE's 2, 4 or 8 lanes.
 */
static unsigned int ospi_addr_lanes(XlnxVersalOspi *s, uint32_t addr_type)
{
    unsigned int itype = ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG,
                                          INSTR_TYPE_FLD);

    return (s->ti_k3 && itype) ? itype : addr_type;
}

static void ospi_tx_fifo_push_rd_dummy(XlnxVersalOspi *s)
{
    ospi_tx_fifo_push_dummy(s,
        ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG,
                         DUMMY_RD_CLK_CYCLES_FLD),
        ospi_addr_lanes(s, ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG,
                                            ADDR_XFER_TYPE_STD_MODE_FLD)));
}

static void ospi_tx_fifo_push_wr_dummy(XlnxVersalOspi *s)
{
    ospi_tx_fifo_push_dummy(s,
        ARRAY_FIELD_EX32(s->regs, DEV_INSTR_WR_CONFIG_REG,
                         DUMMY_WR_CLK_CYCLES_FLD),
        ospi_addr_lanes(s, ARRAY_FIELD_EX32(s->regs, DEV_INSTR_WR_CONFIG_REG,
                                            ADDR_XFER_TYPE_STD_MODE_FLD)));
}

static void ospi_tx_fifo_push_stig_addr(XlnxVersalOspi *s)
{
    uint32_t flash_addr = s->regs[R_FLASH_CMD_ADDR_REG];
    unsigned int addr_bytes = ospi_stig_addr_len(s);

    ospi_tx_fifo_push_address_raw(s, flash_addr, addr_bytes);
}

static void ospi_tx_fifo_push_rd_op_addr(XlnxVersalOspi *s, uint32_t flash_addr)
{
    uint8_t inst_code = ospi_get_rd_opcode(s);
    bool xip = s->ti_k3 &&
               (s->xip_active ||
                ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENTER_XIP_MODE_IMM_FLD));

    fifo8_reset(&s->tx_fifo);

    /* Push read opcode (TI: none in XIP mode) */
    if (!xip) {
        ospi_tx_fifo_push_opcode(s, inst_code, OSPI_EXT(EXT_READ_OPCODE_FLD));
    }

    /* Push read address */
    ospi_tx_fifo_push_address(s, flash_addr);

    /* TI: the mode bits follow the address (with CRC: the address CRC) */
    if (!ospi_tx_fifo_push_addr_crc(s, flash_addr) && s->ti_k3 &&
        ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG,
                         MODE_BIT_ENABLE_FLD)) {
        fifo8_push(&s->tx_fifo,
                   ARRAY_FIELD_EX32(s->regs, MODE_BIT_CONFIG_REG, MODE_FLD));
    }

    ospi_tx_fifo_push_rd_dummy(s);

    /* TI: XIP state after this read */
    if (s->ti_k3) {
        s->xip_active =
            ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENTER_XIP_MODE_FLD) ||
            ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENTER_XIP_MODE_IMM_FLD);
    }
}

static void ospi_tx_fifo_push_stig_wr_data(XlnxVersalOspi *s)
{
    uint64_t data = s->regs[R_FLASH_WR_DATA_LOWER_REG];
    int wr_data_len = ospi_stig_wr_data_len(s);
    int i;

    data |= (uint64_t) s->regs[R_FLASH_WR_DATA_UPPER_REG] << 32;
    for (i = 0; i < wr_data_len; i++) {
        int shift = i * 8;
        fifo8_push(&s->tx_fifo, data >> shift);
    }
}

static void ospi_tx_fifo_push_stig_rd_data(XlnxVersalOspi *s)
{
    int rd_data_len;
    int i;

    if (ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, STIG_MEM_BANK_EN_FLD)) {
        rd_data_len = ospi_stig_membank_rd_bytes(s);
    } else {
        rd_data_len = ospi_stig_rd_data_len(s);
    }

    /* transmit second part (data) */
    for (i = 0; i < rd_data_len; ++i) {
        fifo8_push(&s->tx_fifo, 0);
    }
}

static void ospi_rx_fifo_pop_stig_rd_data(XlnxVersalOspi *s)
{
    int size = ospi_stig_rd_data_len(s);
    uint8_t bytes[8] = {};
    int i;

    size = MIN(fifo8_num_used(&s->rx_fifo), size);

    assert(size <= 8);

    for (i = 0; i < size; i++) {
        bytes[i] = fifo8_pop(&s->rx_fifo);
    }

    s->regs[R_FLASH_RD_DATA_LOWER_REG] = ldl_le_p(bytes);
    s->regs[R_FLASH_RD_DATA_UPPER_REG] = ldl_le_p(bytes + 4);
}

static void ospi_ind_read(XlnxVersalOspi *s, uint32_t flash_addr, uint32_t len)
{
    int i;

    /* Create first section of read cmd */
    ospi_tx_fifo_push_rd_op_addr(s, flash_addr);

    /* transmit first part */
    ospi_update_cs_lines(s);
    ospi_flush_txfifo(s);

    fifo8_reset(&s->rx_fifo);

    if (ospi_crc_on(s)) {
        /* TI 12.3.2.3.15: two RX CRC bytes after each data chunk */
        unsigned int chunk = ospi_crc_chunk(s), n = 0;
        uint8_t crc = 0;

        for (i = 0; i < len; ++i) {
            uint8_t b = ssi_transfer(s->spi, 0);

            fifo8_push(&s->rx_sram, b);
            crc ^= b;
            if (++n == chunk) {
                ospi_rx_crc_check(s, crc);
                crc = 0;
                n = 0;
            }
        }
        ospi_disable_cs(s);
        return;
    }

    /* transmit second part (data) */
    for (i = 0; i < len; ++i) {
        fifo8_push(&s->tx_fifo, 0);
    }
    ospi_flush_txfifo(s);

    for (i = 0; i < len; ++i) {
        fifo8_push(&s->rx_sram, fifo8_pop(&s->rx_fifo));
    }

    /* done */
    ospi_disable_cs(s);
}

static unsigned int ospi_dma_burst_size(XlnxVersalOspi *s)
{
    return 1 << ARRAY_FIELD_EX32(s->regs,
                                 DMA_PERIPH_CONFIG_REG,
                                 NUM_BURST_REQ_BYTES_FLD);
}

static unsigned int ospi_dma_single_size(XlnxVersalOspi *s)
{
    return 1 << ARRAY_FIELD_EX32(s->regs,
                                 DMA_PERIPH_CONFIG_REG,
                                 NUM_SINGLE_REQ_BYTES_FLD);
}

static void ind_rd_inc_num_done(XlnxVersalOspi *s)
{
    unsigned int done = ARRAY_FIELD_EX32(s->regs,
                                         INDIRECT_READ_XFER_CTRL_REG,
                                         NUM_IND_OPS_DONE_FLD);
    if (done < IND_OPS_DONE_MAX) {
        done++;
    }
    done &= 0x3;
    ARRAY_FIELD_DP32(s->regs, INDIRECT_READ_XFER_CTRL_REG,
                     NUM_IND_OPS_DONE_FLD, done);
}

static void ospi_ind_rd_completed(XlnxVersalOspi *s)
{
    ARRAY_FIELD_DP32(s->regs, INDIRECT_READ_XFER_CTRL_REG,
                     IND_OPS_DONE_STATUS_FLD, 1);

    ind_rd_inc_num_done(s);
    ospi_ind_op_next(s->rd_ind_op);
    if (ospi_ind_op_all_completed(s)) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_OP_DONE_FLD_MASK);
    }
}

static void ospi_dma_read(XlnxVersalOspi *s)
{
    IndOp *op = s->rd_ind_op;
    uint32_t dma_len = op->num_bytes;
    uint32_t burst_sz = ospi_dma_burst_size(s);
    uint32_t single_sz = ospi_dma_single_size(s);
    uint32_t ind_trig_range;
    uint32_t remainder;
    XlnxCSUDMAClass *xcdc;

    if (!s->dma_src) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI DMA interface enabled, but no DMA is connected\n");
        return;
    }
    xcdc = XLNX_CSU_DMA_GET_CLASS(s->dma_src);

    ind_trig_range = (1 << ARRAY_FIELD_EX32(s->regs,
                                            INDIRECT_TRIGGER_ADDR_RANGE_REG,
                                            IND_RANGE_WIDTH_FLD));
    remainder = dma_len % burst_sz;
    remainder = remainder % single_sz;
    if (burst_sz > ind_trig_range || single_sz > ind_trig_range ||
        remainder != 0) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI DMA burst size / single size config error\n");
    }

    s->src_dma_inprog = true;
    if (xcdc->read(s->dma_src, 0, dma_len) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "OSPI DMA configuration error\n");
    }
    s->src_dma_inprog = false;
}

static void ospi_do_ind_read(XlnxVersalOspi *s)
{
    IndOp *op = s->rd_ind_op;
    uint32_t next_b;
    uint32_t end_b;
    uint32_t len;
    bool start_dma = IS_IND_DMA_START(op) && !s->src_dma_inprog;

    /* Continue to read flash until we run out of space in sram */
    while (!ospi_ind_op_completed(op) && ospi_rd_sram_free(s)) {
        /* Read requested number of bytes, max bytes limited to size of sram */
        next_b = ind_op_next_byte(op);
        end_b = next_b + ospi_rd_sram_free(s);
        end_b = MIN(end_b, ind_op_end_byte(op));

        len = end_b - next_b;
        ospi_ind_read(s, next_b, len);
        ind_op_advance(op, len);

        if (s->ti_k3) {
            /* TI: the fill level reaching the watermark (0: off) */
            if (ospi_ind_rd_watermark_enabled(s) &&
                fifo8_num_used(&s->rx_sram) >=
                s->regs[R_INDIRECT_READ_XFER_WATERMARK_REG]) {
                set_irq(s,
                        R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
            }
        } else if (ospi_ind_rd_watermark_enabled(s)) {
            ARRAY_FIELD_DP32(s->regs, IRQ_STATUS_REG,
                             INDIRECT_XFER_LEVEL_BREACH_FLD, 1);
            set_irq(s,
                    R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
        }

        if (!s->src_dma_inprog &&
            ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DMA_IF_FLD)) {
            ospi_dma_read(s);
        }
    }

    /* Set sram full */
    if (fifo8_num_used(&s->rx_sram) >= ospi_rd_sram_cap(s)) {
        ARRAY_FIELD_DP32(s->regs,
                         INDIRECT_READ_XFER_CTRL_REG, SRAM_FULL_FLD, 1);
        set_irq(s, R_IRQ_STATUS_REG_INDRD_SRAM_FULL_FLD_MASK);
    }

    /* Signal completion if done, unless inside recursion via ospi_dma_read */
    if (!ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DMA_IF_FLD) || start_dma) {
        if (ospi_ind_op_completed(op)) {
            ospi_ind_rd_completed(s);
        }
    }
}

/* Transmit write enable instruction */
static void ospi_transmit_wel(XlnxVersalOspi *s, bool ahb_decoder_cs,
                              hwaddr addr)
{
    fifo8_reset(&s->tx_fifo);
    ospi_tx_fifo_push_opcode(s, s->ti_k3 ?
        ARRAY_FIELD_EX32(s->regs, OPCODE_EXT_UPPER_REG, WEL_OPCODE_FLD) : WREN,
        ARRAY_FIELD_EX32(s->regs, OPCODE_EXT_UPPER_REG, EXT_WEL_OPCODE_FLD));

    if (ahb_decoder_cs) {
        ospi_ahb_decoder_enable_cs(s, addr);
    } else {
        ospi_update_cs_lines(s);
    }

    ospi_flush_txfifo(s);
    ospi_disable_cs(s);

    fifo8_reset(&s->rx_fifo);
}

/* TI: virtual time of @cycles reference clocks */
static uint64_t ospi_ti_ref_ns(XlnxVersalOspi *s, uint64_t cycles)
{
    /*
     * TI: OSPI_RCLK, the mux of CTRLMMR_MCU_OSPIn_CLKSEL CLK_SEL (TRM
     * 12.3.2.1.3 Table 12-209), through the "rclk" input; "ref-clk-hz"
     * while nothing drives it
     */
    uint64_t hz = clock_has_source(s->rclk) ? clock_get_hz(s->rclk) : 0;

    return muldiv64(cycles, NANOSECONDS_PER_SECOND,
                    hz ? hz : (s->ref_clk_hz ?: 1));
}

/* TI: one SPI clock, the reference clock over 2 * (MSTR_BAUD_DIV + 1) */
static uint64_t ospi_ti_sclk_ns(XlnxVersalOspi *s)
{
    uint32_t div = 2 * (ARRAY_FIELD_EX32(s->regs, CONFIG_REG,
                                         MSTR_BAUD_DIV_FLD) + 1);

    return MAX(1, ospi_ti_ref_ns(s, div));
}

static uint64_t ospi_ti_poll_period_ns(XlnxVersalOspi *s)
{
    uint64_t clocks = 16 + 1 + ARRAY_FIELD_EX32(s->regs,
                                                POLLING_FLASH_STATUS_REG,
                                                DEVICE_STATUS_NB_DUMMY);
    /*
     * TI DEV_DELAY: each poll is one chip-select cycle on the same device,
     * D_INIT before its first bit, D_AFTER after its last, then D_NSS high
     * (D_BTWN is for a change of device and has no place here)
     */
    uint64_t gap = ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG, D_INIT_FLD) +
                   ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG, D_AFTER_FLD) +
                   ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG, D_NSS_FLD) +
                   ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                                    POLL_REP_DELAY_FLD);

    return clocks * ospi_ti_sclk_ns(s) + ospi_ti_ref_ns(s, gap);
}

/* TI: one status poll of the auto-polling phase */
static uint8_t ospi_ti_poll_once(XlnxVersalOspi *s)
{
    uint8_t st;

    fifo8_reset(&s->tx_fifo);
    ospi_tx_fifo_push_opcode(s,
        ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG, OPCODE_FLD),
        OSPI_EXT(EXT_POLL_OPCODE_FLD));
    ospi_tx_fifo_push_dummy(s,
        ARRAY_FIELD_EX32(s->regs, POLLING_FLASH_STATUS_REG,
                         DEVICE_STATUS_NB_DUMMY),
        ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG,
                         INSTR_TYPE_FLD));
    if (s->poll_ahb_cs) {
        ospi_ahb_decoder_enable_cs(s, s->poll_addr);
    } else {
        ospi_update_cs_lines(s);
    }
    ospi_flush_txfifo(s);
    fifo8_reset(&s->rx_fifo);
    fifo8_push(&s->tx_fifo, 0);
    ospi_flush_txfifo(s);
    st = fifo8_pop(&s->rx_fifo);
    ospi_disable_cs(s);
    fifo8_reset(&s->rx_fifo);
    ARRAY_FIELD_DP32(s->regs, POLLING_FLASH_STATUS_REG, DEVICE_STATUS_FLD, st);
    ARRAY_FIELD_DP32(s->regs, POLLING_FLASH_STATUS_REG,
                     DEVICE_STATUS_VALID_FLD, 1);
    return st;
}

static void ospi_ti_poll_end(XlnxVersalOspi *s)
{
    s->polling = false;
    timer_del(s->poll_timer);
}

/*
 * TI: the auto-polling phase, from its start and from each timer tick.
 * Polls that match follow each other at once; after one that does not, the
 * next comes one poll period later. In a long busy phase the model polls
 * the flash every k periods only and counts the k - 1 polls between as
 * failed, with k so that the expiry still falls on its own poll.
 */
/*
 * TI 12.3.2.3.13: the legacy poll (RDSR, POLLING_BIT_INDEX 0 = WIP at
 * POLLING_POLARITY 0) goes on until both WIP and the write enable latch
 * read 0; at polarity 1 (a ready bit that reads 1) the polled bit alone.
 * True while such a poll still finds WEL (status bit 1) set.
 * HW-VERIFY(ospi-wel): WEL is checked only with POLLING_BIT_INDEX 0 and POLLING_POLARITY 0, at other bit indexes the polled bit alone ends the phase; TI: TRM 12.3.2.3.13 names WIP and WEL for the RDSR poll, the sheets' WRITE_COMPLETION_CTRL[10:8] name one polled bit; check: on a board set DEV_INSTR_WR_CONFIG 0x47040008 to 0 (opcode NOP, the controller still sends WREN) and do a direct write of 0 to offset 0 with WRITE_COMPLETION_CTRL 0x00018005 and NO_OF_POLLS_BEF_EXP 10: IRQ_STATUS bit 13 (POLL_EXP) set means WEL is polled
 */
static bool ospi_ti_poll_wel(XlnxVersalOspi *s, uint8_t st)
{
    return !ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                             POLLING_BIT_INDEX_FLD) &&
           !ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                             POLLING_POLARITY_FLD) &&
           (st & 2);
}

static void ospi_ti_poll_run(XlnxVersalOspi *s)
{
    unsigned int need = MAX(1, ARRAY_FIELD_EX32(s->regs,
                                                WRITE_COMPLETION_CTRL_REG,
                                                POLL_COUNT_FLD));
    unsigned int bit = ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                                        POLLING_BIT_INDEX_FLD);
    unsigned int pol = ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                                        POLLING_POLARITY_FLD);
    bool expire = ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                                   ENABLE_POLLING_EXP_FLD);
    uint32_t max = s->regs[R_NO_OF_POLLS_BEF_EXP_REG];
    uint64_t period, k;

    for (;;) {
        uint8_t st;

        if (expire && s->poll_n >= max) {
            set_irq(s, R_IRQ_STATUS_REG_POLL_EXP_INT_FLD_MASK);
            ospi_ti_poll_end(s);
            return;
        }
        st = ospi_ti_poll_once(s);
        s->poll_n++;
        if (((st >> bit) & 1) != pol || ospi_ti_poll_wel(s, st)) {
            s->poll_ok = 0;
            break;
        }
        if (++s->poll_ok >= need) {
            ospi_ti_poll_end(s);
            return;
        }
    }

    period = ospi_ti_poll_period_ns(s);
    k = 1;
    if (s->poll_n > 64) {
        k = MIN(s->poll_n / 8, MAX(1, TI_POLL_MAX_GAP_NS / period));
    }
    if (expire) {
        k = MIN(k, (uint64_t)max - s->poll_n + 1);
    }
    s->poll_n += k - 1;
    timer_mod(s->poll_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + k * period);
}

static void ospi_ti_poll_timer(void *opaque)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    if (s->polling) {
        ospi_ti_poll_run(s);
    }
    ospi_ti_kick(s);
}

/* TI: auto HW polling after a program operation (see "TI's controller") */
static void ospi_auto_poll(XlnxVersalOspi *s, bool ahb_decoder_cs,
                           hwaddr addr)
{
    if (!s->ti_k3 ||
        ARRAY_FIELD_EX32(s->regs, WRITE_COMPLETION_CTRL_REG,
                         DISABLE_POLLING_FLD)) {
        return;
    }
    s->polling = true;
    s->poll_ahb_cs = ahb_decoder_cs;
    s->poll_addr = addr;
    s->poll_n = 0;
    s->poll_ok = 0;
    timer_del(s->poll_timer);
    ospi_ti_poll_run(s);
}

static void ospi_ind_write(XlnxVersalOspi *s, uint32_t flash_addr, uint32_t len)
{
    bool ahb_decoder_cs = false;
    uint8_t inst_code;
    int i;

    assert(fifo8_num_used(&s->tx_sram) >= len);

    if (!ARRAY_FIELD_EX32(s->regs, DEV_INSTR_WR_CONFIG_REG, WEL_DIS_FLD)) {
        ospi_transmit_wel(s, ahb_decoder_cs, 0);
    }

    /* reset fifos */
    fifo8_reset(&s->tx_fifo);
    fifo8_reset(&s->rx_fifo);

    /* Push write opcode */
    inst_code = ospi_get_wr_opcode(s);
    ospi_tx_fifo_push_opcode(s, inst_code, OSPI_EXT(EXT_WRITE_OPCODE_FLD));

    /* Push write address */
    ospi_tx_fifo_push_address(s, flash_addr);
    ospi_tx_fifo_push_addr_crc(s, flash_addr);
    ospi_tx_fifo_push_wr_dummy(s);

    if (ospi_crc_on(s)) {
        /* TI 12.3.2.3.15: a TX CRC byte after each data chunk */
        unsigned int n = 0;
        uint8_t crc = 0;

        ospi_update_cs_lines(s);
        ospi_flush_txfifo(s);
        for (i = 0; i < len; i++) {
            uint8_t b = fifo8_pop(&s->tx_sram);

            ssi_transfer(s->spi, b);
            ospi_tx_crc_byte(s, b, &crc, &n, false);
        }
        ospi_tx_crc_end(s, n);
    } else {
        /* data */
        for (i = 0; i < len; i++) {
            fifo8_push(&s->tx_fifo, fifo8_pop(&s->tx_sram));
        }

        /* transmit */
        ospi_update_cs_lines(s);
        ospi_flush_txfifo(s);
    }

    /* done */
    ospi_disable_cs(s);
    fifo8_reset(&s->rx_fifo);

    ospi_auto_poll(s, ahb_decoder_cs, 0);
}

static void ind_wr_inc_num_done(XlnxVersalOspi *s)
{
    unsigned int done = ARRAY_FIELD_EX32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                                         NUM_IND_OPS_DONE_FLD);
    if (done < IND_OPS_DONE_MAX) {
        done++;
    }
    done &= 0x3;
    ARRAY_FIELD_DP32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                     NUM_IND_OPS_DONE_FLD, done);
}

static void ospi_ind_wr_completed(XlnxVersalOspi *s)
{
    ARRAY_FIELD_DP32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                     IND_OPS_DONE_STATUS_FLD, 1);
    ind_wr_inc_num_done(s);
    ospi_ind_op_next(s->wr_ind_op);
    /* Set indirect op done interrupt if enabled */
    if (ospi_ind_op_all_completed(s)) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_OP_DONE_FLD_MASK);
    }
}

static void ospi_do_indirect_write(XlnxVersalOspi *s)
{
    uint32_t write_watermark = s->regs[R_INDIRECT_WRITE_XFER_WATERMARK_REG];
    uint32_t pagesz = ospi_get_page_sz(s);
    uint32_t page_mask = ~(pagesz - 1);
    IndOp *op = s->wr_ind_op;
    uint32_t next_b;
    uint32_t end_b;
    uint32_t len;

    /* Write out tx_fifo in maximum page sz chunks */
    while (!ospi_ind_op_completed(op) && fifo8_num_used(&s->tx_sram) > 0) {
        next_b = ind_op_next_byte(op);
        end_b = next_b +  MIN(fifo8_num_used(&s->tx_sram), pagesz);

        /* Dont cross page boundary */
        if ((end_b & page_mask) > next_b) {
            end_b &= page_mask;
        }

        len = end_b - next_b;
        len = MIN(len, op->num_bytes - op->done_bytes);
        ospi_ind_write(s, next_b, len);
        ind_op_advance(op, len);
    }

    /*
     * Always set indirect transfer level breached interrupt if enabled
     * (write watermark > 0) since the tx_sram always will be emptied
     */
    if (s->ti_k3) {
        /* TI: the fill falling below the watermark (all ones: off) */
        if (write_watermark != UINT32_MAX &&
            fifo8_num_used(&s->tx_sram) < write_watermark) {
            set_irq(s, R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
        }
    } else if (write_watermark > 0) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
    }

    /* Signal completions if done */
    if (ospi_ind_op_completed(op)) {
        ospi_ind_wr_completed(s);
    }
}

/*
 * TI: the indirect read controller's flash side: fills the read partition,
 * goes on to the queued read, raises the watermark, last-byte, SRAM-full
 * and completion events. @force: an access that the hardware would hold
 * with wait states is served although the auto-polling phase is not over.
 */
static void ospi_ti_ind_rd_run(XlnxVersalOspi *s, bool force)
{
    IndOp *op = s->rd_ind_op;
    uint32_t wm = s->regs[R_INDIRECT_READ_XFER_WATERMARK_REG];

    while (!op->completed) {
        unsigned int space = ospi_rd_sram_free(s);
        uint32_t len;

        if ((s->polling || ospi_ti_hold(s)) && !force) {
            break;
        }
        if (!space) {
            ARRAY_FIELD_DP32(s->regs,
                             INDIRECT_READ_XFER_CTRL_REG, SRAM_FULL_FLD, 1);
            set_irq(s, R_IRQ_STATUS_REG_INDRD_SRAM_FULL_FLD_MASK);
            break;
        }
        len = MIN(space, op->num_bytes - op->done_bytes);
        ospi_ind_read(s, ind_op_next_byte(op), len);
        ind_op_advance(op, len);
        if (wm && fifo8_num_used(&s->rx_sram) >= wm) {
            set_irq(s, R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
        }
        if (op->completed) {
            /* the final byte is in the SRAM (12.3.2.3.10.1) */
            if (wm) {
                set_irq(s,
                        R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
            }
            ARRAY_FIELD_DP32(s->regs, INDIRECT_READ_XFER_CTRL_REG,
                             IND_OPS_DONE_STATUS_FLD, 1);
            ind_rd_inc_num_done(s);
            ospi_ind_op_next(op);
            set_irq(s, R_IRQ_STATUS_REG_INDIRECT_OP_DONE_FLD_MASK);
        }
        force = false;
    }
}

/* TI: a read whose bytes the bus has all taken leaves the storage */
static void ospi_ti_rd_bus_advance(XlnxVersalOspi *s)
{
    while (s->rd_bus_n && !s->rd_bus_left[0] &&
           (s->rd_bus_n > 1 || s->rd_ind_op[0].completed)) {
        s->rd_bus_left[0] = s->rd_bus_left[1];
        s->rd_bus_left[1] = 0;
        s->rd_bus_n--;
    }
}

static void ospi_ti_ind_rd_start(XlnxVersalOspi *s)
{
    IndOp *op = s->rd_ind_op;

    ospi_ti_rd_bus_advance(s);
    if (s->rd_bus_n >= 2 || (!op[0].completed && !op[1].completed)) {
        /* both indirect operation slots already queued */
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_TRANSFER_REJECT_FLD_MASK);
        return;
    }
    if (!s->rd_bus_n) {
        fifo8_reset(&s->rx_sram);
    }
    if (!op->completed) {
        op++;
    }
    /* the start address and the count are sampled (12.3.2.3.10.3) */
    op->flash_addr = s->regs[R_INDIRECT_READ_XFER_START_REG];
    op->num_bytes = s->regs[R_INDIRECT_READ_XFER_NUM_BYTES_REG];
    op->done_bytes = 0;
    op->completed = false;
    s->rd_bus_left[s->rd_bus_n++] = op->num_bytes;
    ospi_ti_ind_rd_run(s, false);
    ospi_ti_rd_bus_advance(s);
}

static void ospi_ti_ind_rd_cancel(XlnxVersalOspi *s)
{
    ospi_ind_op_cancel(s->rd_ind_op);
    fifo8_reset(&s->rx_sram);
    s->rd_bus_n = 0;
    s->rd_bus_left[0] = 0;
    s->rd_bus_left[1] = 0;
}

/* TI: a data interface read in the trigger range pops the SRAM */
static uint64_t ospi_ti_indac_read(XlnxVersalOspi *s, unsigned int size)
{
    uint8_t bytes[8] = {};
    unsigned int n, i;

    if (fifo8_is_empty(&s->rx_sram) && !s->rd_ind_op[0].completed) {
        ospi_ti_ind_rd_run(s, true);
    }
    ospi_ti_rd_bus_advance(s);
    /* the last word of a read is padded with zeros */
    n = MIN(size, fifo8_num_used(&s->rx_sram));
    n = MIN(n, s->rd_bus_n ? s->rd_bus_left[0] : 0);
    for (i = 0; i < n; i++) {
        bytes[i] = fifo8_pop(&s->rx_sram);
    }
    if (s->rd_bus_n) {
        s->rd_bus_left[0] -= n;
    }
    ospi_ti_rd_bus_advance(s);
    ospi_ti_ind_rd_run(s, false);
    return ldq_le_p(bytes);
}

/* TI: the bytes the indirect write(s) in storage still take from the bus */
static uint32_t ospi_ti_wr_need(XlnxVersalOspi *s, bool current_only)
{
    IndOp *op = s->wr_ind_op;
    uint32_t used = fifo8_num_used(&s->tx_sram);
    uint32_t in0, need;

    if (op[0].completed) {
        return 0;
    }
    in0 = MIN(used, op[0].num_bytes - op[0].done_bytes);
    need = op[0].num_bytes - op[0].done_bytes - in0;
    if (!op[1].completed && (!need || !current_only)) {
        need += op[1].num_bytes - (used - in0);
    }
    return need;
}

/*
 * TI: the indirect write controller's flash side (12.3.2.3.10.2): write
 * bursts start when the SRAM holds a page (or is full) or all remaining
 * bytes of the transfer, and go on until what the SRAM holds is written,
 * one burst up to each page boundary (sheet DEV_SIZE_CONFIG: "FLASH writes
 * up to and across page boundaries"), each followed by its auto-polling
 * phase.
 */
static void ospi_ti_ind_wr_run(XlnxVersalOspi *s, bool force)
{
    IndOp *op = s->wr_ind_op;
    uint32_t wm = s->regs[R_INDIRECT_WRITE_XFER_WATERMARK_REG];
    uint32_t pagesz = ospi_get_page_sz(s) ?: 1;

    while (!op->completed) {
        uint32_t rem = op->num_bytes - op->done_bytes;
        uint32_t used = fifo8_num_used(&s->tx_sram);
        uint32_t in_op = MIN(used, rem);
        uint32_t next_b, len;

        if ((s->polling || ospi_ti_hold(s)) && !force) {
            break;
        }
        if (!rem) {
            ARRAY_FIELD_DP32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                             IND_OPS_DONE_STATUS_FLD, 1);
            ind_wr_inc_num_done(s);
            ospi_ind_op_next(op);
            set_irq(s, R_IRQ_STATUS_REG_INDIRECT_OP_DONE_FLD_MASK);
            s->wr_burst = false;
            continue;
        }
        if (!in_op) {
            s->wr_burst = false;
            break;
        }
        if (!s->wr_burst) {
            if (in_op < rem && in_op < MIN(pagesz, ospi_wr_sram_cap(s))) {
                break;
            }
            /* what the SRAM holds goes out, a burst per device page */
            s->wr_burst = true;
        }
        next_b = ind_op_next_byte(op);
        len = MIN(in_op, pagesz - next_b % pagesz);
        ospi_ind_write(s, next_b, len);
        op->done_bytes += len;
        /* the level falls below the watermark (all ones: off) */
        if (wm != UINT32_MAX && used >= wm && used - len < wm) {
            set_irq(s, R_IRQ_STATUS_REG_INDIRECT_XFER_LEVEL_BREACH_FLD_MASK);
        }
        force = false;
    }
}

static void ospi_ti_ind_wr_start(XlnxVersalOspi *s)
{
    IndOp *op = s->wr_ind_op;

    if (!op[0].completed && !op[1].completed) {
        set_irq(s, R_IRQ_STATUS_REG_INDIRECT_TRANSFER_REJECT_FLD_MASK);
        return;
    }
    if (op->completed) {
        fifo8_reset(&s->tx_sram);
        s->wr_burst = false;
    } else {
        op++;
    }
    op->flash_addr = s->regs[R_INDIRECT_WRITE_XFER_START_REG];
    op->num_bytes = s->regs[R_INDIRECT_WRITE_XFER_NUM_BYTES_REG];
    op->done_bytes = 0;
    op->completed = false;
    ospi_ti_ind_wr_run(s, false);
}

/* TI: a data interface write in the trigger range pushes the SRAM */
static void ospi_ti_indac_write(XlnxVersalOspi *s, uint64_t value,
                                unsigned int size)
{
    uint32_t need = ospi_ti_wr_need(s, true);
    uint32_t take = MIN(size, need);
    uint32_t cap = MIN(ospi_wr_sram_cap(s), TXFF_SZ);
    unsigned int i;

    if (s->wr_ind_op[0].completed || !need) {
        qemu_log_mask(LOG_GUEST_ERROR,
            "OSPI wr into indac area while no indac wr takes data\n");
        return;
    }
    /* the extra bytes of the last word are discarded (12.3.2.3.10.2) */
    if (fifo8_num_used(&s->tx_sram) + take > cap) {
        /* wait states on hardware until the SRAM has room */
        ospi_ti_ind_wr_run(s, true);
    }
    if (fifo8_num_used(&s->tx_sram) + take > cap) {
        qemu_log_mask(LOG_GUEST_ERROR, "OSPI indirect write partition "
                      "overrun: %u bytes dropped\n", take);
        return;
    }
    for (i = 0; i < take; i++) {
        fifo8_push(&s->tx_sram, value >> 8 * i);
    }
    ospi_ti_ind_wr_run(s, false);
}

/*
 * TI: the DMA peripheral request lines (CONFIG ENB_DMA_IF). Read: data in
 * the read partition at or above the read watermark ("the minimum fill
 * level of the SRAM before a DMA peripheral access is permitted"), or the
 * tail of the transfer: a burst request for 2**NUM_BURST_REQ_BYTES bytes
 * or more, else a single one. Write: the level at or below the write
 * watermark ("the maximum fill level ..."), the transfer still taking a
 * burst (single) and the partition having room for it.
 */
static void ospi_ti_update_dma(XlnxVersalOspi *s)
{
    bool single = false, burst = false;

    if (!s->ti_k3) {
        return;
    }
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DMA_IF_FLD)) {
        uint32_t bsz = ospi_dma_burst_size(s);
        uint32_t ssz = ospi_dma_single_size(s);
        uint32_t rd = fifo8_num_used(&s->rx_sram);
        uint32_t wr = fifo8_num_used(&s->tx_sram);
        bool rd_tail = s->rd_ind_op[0].completed;

        if (rd && (rd >= s->regs[R_INDIRECT_READ_XFER_WATERMARK_REG] ||
                   rd_tail)) {
            if (rd >= bsz) {
                burst = true;
            } else if (rd >= ssz || rd_tail) {
                single = true;
            }
        }
        if (!s->wr_ind_op[0].completed &&
            wr <= s->regs[R_INDIRECT_WRITE_XFER_WATERMARK_REG]) {
            uint32_t need = ospi_ti_wr_need(s, false);
            uint32_t room = MIN(ospi_wr_sram_cap(s), TXFF_SZ) - wr;

            if (need >= bsz && room >= bsz) {
                burst = true;
            } else if (need && room >= MIN(ssz, need)) {
                single = true;
            }
        }
    }
    qemu_set_irq(s->dma_req[0], single);
    qemu_set_irq(s->dma_req[1], burst);
}

static bool ospi_ti_legacy(XlnxVersalOspi *s)
{
    return s->ti_k3 &&
           ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_LEGACY_IP_MODE_FLD);
}

/* TI legacy SPI mode: the small FIFOs' status bits (IRQ_STATUS[11:8]) */
static void ospi_ti_legacy_irqs(XlnxVersalOspi *s)
{
    unsigned int tx, rx;

    if (!ospi_ti_legacy(s)) {
        return;
    }
    tx = fifo8_num_used(&s->leg_tx);
    rx = fifo8_num_used(&s->leg_rx);
    if (tx < ARRAY_FIELD_EX32(s->regs, TX_THRESH_REG, LEVEL_FLD)) {
        set_irq(s, R_IRQ_STATUS_REG_TX_FIFO_NOT_FULL_FLD_MASK);
    }
    if (tx == TI_LEGACY_FIFO) {
        set_irq(s, R_IRQ_STATUS_REG_TX_FIFO_FULL_FLD_MASK);
    }
    if (rx && rx >= ARRAY_FIELD_EX32(s->regs, RX_THRESH_REG, LEVEL_FLD)) {
        set_irq(s, R_IRQ_STATUS_REG_RX_FIFO_NOT_EMPTY_FLD_MASK);
    }
    if (rx == TI_LEGACY_FIFO) {
        set_irq(s, R_IRQ_STATUS_REG_RX_FIFO_FULL_FLD_MASK);
    }
}

static void ospi_ti_legacy_stop(XlnxVersalOspi *s)
{
    timer_del(s->leg_timer);
    if (s->leg_cs) {
        ospi_disable_cs(s);
        s->leg_cs = false;
    }
    s->leg_off_cs = UINT32_MAX;
    fifo8_reset(&s->leg_tx);
    fifo8_reset(&s->leg_rx);
}

/* TI: the device the chip-select lines select (CONFIG[13:9]) */
static uint32_t ospi_ti_cs_value(XlnxVersalOspi *s)
{
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, PERIPH_SEL_DEC_FLD)) {
        return 0x10 | ARRAY_FIELD_EX32(s->regs, CONFIG_REG,
                                       PERIPH_CS_LINES_FLD);
    }
    return single_cs(s);
}

/*
 * TI legacy SPI mode: the serialiser, one byte per 8 SPI clocks. DEV_DELAY
 * (sheet 121/122): the chip select goes inactive one byte time after the
 * last byte and D_AFTER reference clocks more; the next activation waits
 * D_NSS reference clocks after that on the same device, D_BTWN on another
 * one, and the first bit comes D_INIT reference clocks after it.
 */
static void ospi_ti_legacy_timer(void *opaque)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    if (fifo8_is_empty(&s->leg_tx)) {
        /* the TX FIFO has run empty: the chip select goes inactive */
        ospi_disable_cs(s);
        s->leg_cs = false;
        s->leg_off_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        s->leg_off_cs = ospi_ti_cs_value(s);
    } else {
        uint8_t rx = ssi_transfer(s->spi, fifo8_pop(&s->leg_tx));
        uint64_t next = 8 * ospi_ti_sclk_ns(s);

        if (fifo8_is_full(&s->leg_rx)) {
            set_irq(s, R_IRQ_STATUS_REG_RECV_OVERFLOW_FLD_MASK);
        } else {
            fifo8_push(&s->leg_rx, rx);
        }
        if (fifo8_is_empty(&s->leg_tx)) {
            next += ospi_ti_ref_ns(s, ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG,
                                                       D_AFTER_FLD));
        }
        timer_mod(s->leg_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + next);
    }
    ospi_ti_legacy_irqs(s);
    ospi_update_irq_line(s);
}

static void ospi_ti_legacy_write(XlnxVersalOspi *s, uint64_t value,
                                 unsigned int size)
{
    unsigned int i;

    for (i = 0; i < size; i++) {
        if (fifo8_is_full(&s->leg_tx)) {
            qemu_log_mask(LOG_GUEST_ERROR, "OSPI legacy mode: write to the "
                          "full TX FIFO, %u bytes dropped\n", size - i);
            break;
        }
        fifo8_push(&s->leg_tx, value >> 8 * i);
    }
    if (!s->leg_cs && !fifo8_is_empty(&s->leg_tx)) {
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        int64_t start = now;

        if (s->leg_off_cs != UINT32_MAX) {
            /* TI DEV_DELAY: D_NSS on the same device, D_BTWN on another */
            uint32_t gap = s->leg_off_cs == ospi_ti_cs_value(s) ?
                ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG, D_NSS_FLD) :
                ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG, D_BTWN_FLD);

            start = MAX(now, s->leg_off_ns + (int64_t)ospi_ti_ref_ns(s, gap));
        }
        ospi_update_cs_lines(s);
        s->leg_cs = true;
        timer_mod(s->leg_timer, start +
                  ospi_ti_ref_ns(s, ARRAY_FIELD_EX32(s->regs, DEV_DELAY_REG,
                                                     D_INIT_FLD)) +
                  8 * ospi_ti_sclk_ns(s));
    }
    ospi_ti_legacy_irqs(s);
    ospi_update_irq_line(s);
}

static uint64_t ospi_ti_legacy_read(XlnxVersalOspi *s, unsigned int size)
{
    uint8_t bytes[8] = {};
    unsigned int i;

    if (fifo8_num_used(&s->leg_rx) < size) {
        qemu_log_mask(LOG_GUEST_ERROR, "OSPI legacy mode: read of %u bytes "
                      "with %u in the RX FIFO\n", size,
                      fifo8_num_used(&s->leg_rx));
    }
    for (i = 0; i < size && !fifo8_is_empty(&s->leg_rx); i++) {
        bytes[i] = fifo8_pop(&s->leg_rx);
    }
    ospi_ti_legacy_irqs(s);
    ospi_update_irq_line(s);
    return ldq_le_p(bytes);
}

/*
 * TI 12.3.2.3.13: which of the four reset outputs RESET_PIN drives, from
 * PERIPH_SEL_DEC and PERIPH_CS_LINES; -1 when the field selects none.
 */
static int ospi_ti_reset_sel(XlnxVersalOspi *s)
{
    unsigned int field = ARRAY_FIELD_EX32(s->regs, CONFIG_REG,
                                          PERIPH_CS_LINES_FLD);
    unsigned int sel;

    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, PERIPH_SEL_DEC_FLD)) {
        return field < TI_OSPI_RESET_OUTS ? field : -1;
    }
    sel = ~single_cs(s) & 0xf;
    return sel ? ctz32(sel) : -1;
}

/* TI: the pins CONFIG drives besides WP# */
static void ospi_ti_update_pins(XlnxVersalOspi *s)
{
    int sel = -1;
    bool dq3 = !ARRAY_FIELD_EX32(s->regs, CONFIG_REG, RESET_CFG_FLD);

    if (!s->ti_k3) {
        return;
    }
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, RESET_PIN_FLD)) {
        sel = ospi_ti_reset_sel(s);
    }
    /* 12.3.2.3.13: RESET_CFG 0 puts the reset on DQ3 */
    for (int i = 0; i < TI_OSPI_RESET_OUTS; i++) {
        qemu_set_irq(s->reset_out[i], dq3 || i != sel);
        qemu_set_irq(s->reset_dq3[i], !dq3 || i != sel);
    }
    qemu_set_irq(s->hold_out,
                 !ARRAY_FIELD_EX32(s->regs, CONFIG_REG, HOLD_PIN_FLD));
}

/* TI: n_ss_in low in master mode is a mode fault (sheet IRQ_STATUS[0]) */
static void ospi_ti_ss_in(void *opaque, int n, int level)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    if (s->ti_k3 && !level &&
        ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
        set_irq(s, R_IRQ_STATUS_REG_MODE_M_FAIL_FLD_MASK);
        ARRAY_FIELD_DP32(s->regs, CONFIG_REG, ENB_SPI_FLD, 0);
        ospi_update_irq_line(s);
    }
}

/* TI: the flash's ECC_FAIL pin, low on an ECC failure (12.3.2.3.15) */
static void ospi_ti_ecc_fail(void *opaque, int n, int level)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    if (s->ti_k3 && !level) {
        set_irq(s, R_IRQ_STATUS_REG_ECC_FAIL_FLD_MASK);
        ospi_update_irq_line(s);
    }
}

/* TI: the indirect controllers go on (after the polling phase, a start) */
static void ospi_ti_kick(XlnxVersalOspi *s)
{
    /* "Indirect write operations will take overall precedence" */
    ospi_ti_ind_wr_run(s, false);
    ospi_ti_ind_rd_run(s, false);
    ospi_ti_update_dma(s);
    ospi_update_irq_line(s);
}

static void ospi_stig_fill_membank(XlnxVersalOspi *s)
{
    int num_rd_bytes = ospi_stig_membank_rd_bytes(s);
    int idx = num_rd_bytes - 8; /* first of last 8 */
    int i;

    for (i = 0; i < num_rd_bytes; i++) {
        s->stig_membank[i] = fifo8_pop(&s->rx_fifo);
    }

    g_assert((idx + 4) < ARRAY_SIZE(s->stig_membank));

    /* Fill in lower upper regs */
    s->regs[R_FLASH_RD_DATA_LOWER_REG] = ldl_le_p(&s->stig_membank[idx]);
    s->regs[R_FLASH_RD_DATA_UPPER_REG] = ldl_le_p(&s->stig_membank[idx + 4]);
}

static void ospi_stig_cmd_exec(XlnxVersalOspi *s)
{
    uint8_t inst_code;

    /* Reset fifos */
    fifo8_reset(&s->tx_fifo);
    fifo8_reset(&s->rx_fifo);

    /* Push write opcode */
    inst_code = ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_OPCODE_FLD);
    ospi_tx_fifo_push_opcode(s, inst_code, OSPI_EXT(EXT_STIG_OPCODE_FLD));

    /* Push address if enabled */
    if (ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, ENB_COMD_ADDR_FLD)) {
        ospi_tx_fifo_push_stig_addr(s);
    }

    /*
     * TI: mode bits right after the address (12.3.2.3.11.1); with CONFIG
     * CRC_ENABLE the address CRC in their place
     */
    if (s->ti_k3 &&
        ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, ENB_MODE_BIT_FLD)) {
        fifo8_push(&s->tx_fifo, ospi_crc_on(s) ?
                   ospi_addr_crc(s->regs[R_FLASH_CMD_ADDR_REG],
                                 ospi_stig_addr_len(s)) :
                   ARRAY_FIELD_EX32(s->regs, MODE_BIT_CONFIG_REG, MODE_FLD));
    }

    /* STIG commands run at the width of the instruction type */
    ospi_tx_fifo_push_dummy(s,
        ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, NUM_DUMMY_CYCLES_FLD),
        ARRAY_FIELD_EX32(s->regs, DEV_INSTR_RD_CONFIG_REG, INSTR_TYPE_FLD));

    /* Enable cs */
    ospi_update_cs_lines(s);

    /* Data */
    if (ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, ENB_WRITE_DATA_FLD)) {
        ospi_tx_fifo_push_stig_wr_data(s);
    } else if (ARRAY_FIELD_EX32(s->regs,
                                FLASH_CMD_CTRL_REG, ENB_READ_DATA_FLD)) {
        /* transmit first part */
        ospi_flush_txfifo(s);
        fifo8_reset(&s->rx_fifo);
        ospi_tx_fifo_push_stig_rd_data(s);
    }

    /* Transmit */
    ospi_flush_txfifo(s);
    ospi_disable_cs(s);

    if (ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, ENB_READ_DATA_FLD)) {
        if (ARRAY_FIELD_EX32(s->regs,
                             FLASH_CMD_CTRL_REG, STIG_MEM_BANK_EN_FLD)) {
            ospi_stig_fill_membank(s);
        } else {
            ospi_rx_fifo_pop_stig_rd_data(s);
        }
    }

    /* TI: ready for another STIG request */
    if (s->ti_k3) {
        set_irq(s, R_IRQ_STATUS_REG_STIG_REQ_INT_FLD_MASK);
    }
}

static uint32_t ospi_block_address(XlnxVersalOspi *s, unsigned int block)
{
    unsigned int block_sz = ospi_get_block_sz(s);
    unsigned int cs = 0;
    uint32_t addr = 0;

    while (cs < s->num_cs && block >= flash_blocks(s, cs)) {
        block -= flash_blocks(s, cs);
        addr += flash_sz(s, cs);
        cs++;
    }
    addr += block * block_sz;
    return addr;
}

static uint32_t ospi_get_wr_prot_addr_low(XlnxVersalOspi *s)
{
    unsigned int block = s->regs[R_LOWER_WR_PROT_REG];

    return ospi_block_address(s, block);
}

static uint32_t ospi_get_wr_prot_addr_upper(XlnxVersalOspi *s)
{
    unsigned int block = s->regs[R_UPPER_WR_PROT_REG];

    /* Get address of first block out of defined range */
    return ospi_block_address(s, block + 1);
}

static bool ospi_is_write_protected(XlnxVersalOspi *s, hwaddr addr)
{
    uint32_t wr_prot_addr_upper = ospi_get_wr_prot_addr_upper(s);
    uint32_t wr_prot_addr_low = ospi_get_wr_prot_addr_low(s);
    bool in_range = false;

    if (addr >= wr_prot_addr_low && addr < wr_prot_addr_upper) {
        in_range = true;
    }

    if (ARRAY_FIELD_EX32(s->regs, WR_PROT_CTRL_REG, INV_FLD)) {
        in_range = !in_range;
    }
    return in_range;
}

static uint64_t ospi_rx_sram_read(XlnxVersalOspi *s, unsigned int size)
{
    uint8_t bytes[8] = {};
    int i;

    if (size < 4 && fifo8_num_used(&s->rx_sram) >= 4) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "OSPI only last read of internal "
                      "sram is allowed to be < 32 bits\n");
    }

    size = MIN(fifo8_num_used(&s->rx_sram), size);

    assert(size <= 8);

    for (i = 0; i < size; i++) {
        bytes[i] = fifo8_pop(&s->rx_sram);
    }

    return ldq_le_p(bytes);
}

static void ospi_tx_sram_write(XlnxVersalOspi *s, uint64_t value,
                               unsigned int size)
{
    int i;
    for (i = 0; i < size && !fifo8_is_full(&s->tx_sram) &&
                fifo8_num_used(&s->tx_sram) < ospi_wr_sram_cap(s); i++) {
        fifo8_push(&s->tx_sram, value >> 8 * i);
    }
}

static uint64_t ospi_do_dac_read(void *opaque, hwaddr addr, unsigned int size)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);
    uint8_t bytes[8] = {};
    int i;

    /* Create first section of read cmd */
    ospi_tx_fifo_push_rd_op_addr(s, (uint32_t) addr);

    /* Enable cs and transmit first part */
    ospi_dac_cs(s, addr);
    ospi_flush_txfifo(s);

    fifo8_reset(&s->rx_fifo);

    /* transmit second part (data) */
    for (i = 0; i < size; ++i) {
        fifo8_push(&s->tx_fifo, 0);
    }
    ospi_flush_txfifo(s);

    /* fill in result */
    size = MIN(fifo8_num_used(&s->rx_fifo), size);

    assert(size <= 8);

    for (i = 0; i < size; i++) {
        bytes[i] = fifo8_pop(&s->rx_fifo);
    }

    /* done */
    ospi_disable_cs(s);

    return ldq_le_p(bytes);
}

static void ospi_do_dac_write(void *opaque,
                              hwaddr addr,
                              uint64_t value,
                              unsigned int size)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);
    bool ahb_decoder_cs = ARRAY_FIELD_EX32(s->regs, CONFIG_REG,
                                           ENABLE_AHB_DECODER_FLD);
    uint8_t inst_code;
    unsigned int i;

    if (!ARRAY_FIELD_EX32(s->regs, DEV_INSTR_WR_CONFIG_REG, WEL_DIS_FLD)) {
        ospi_transmit_wel(s, ahb_decoder_cs, addr);
    }

    /* reset fifos */
    fifo8_reset(&s->tx_fifo);
    fifo8_reset(&s->rx_fifo);

    /* Push write opcode */
    inst_code = ospi_get_wr_opcode(s);
    ospi_tx_fifo_push_opcode(s, inst_code, OSPI_EXT(EXT_WRITE_OPCODE_FLD));

    /* Push write address */
    ospi_tx_fifo_push_address(s, addr);
    ospi_tx_fifo_push_addr_crc(s, addr);
    ospi_tx_fifo_push_wr_dummy(s);

    /* data (TI 12.3.2.3.15: with CRC a TX CRC byte after each chunk) */
    if (ospi_crc_on(s)) {
        unsigned int n = 0;
        uint8_t crc = 0;

        for (i = 0; i < size; i++) {
            fifo8_push(&s->tx_fifo, value >> 8 * i);
            ospi_tx_crc_byte(s, value >> 8 * i, &crc, &n, true);
        }
        ospi_tx_crc_end(s, n);
    } else {
        for (i = 0; i < size; i++) {
            fifo8_push(&s->tx_fifo, value >> 8 * i);
        }
    }

    /* Enable cs and transmit */
    ospi_dac_cs(s, addr);
    ospi_flush_txfifo(s);
    ospi_disable_cs(s);

    fifo8_reset(&s->rx_fifo);

    ospi_auto_poll(s, ahb_decoder_cs, addr);
}

static void flash_cmd_ctrl_mem_reg_post_write(RegisterInfo *reg,
                                              uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
        if (ARRAY_FIELD_EX32(s->regs,
                             FLASH_COMMAND_CTRL_MEM_REG,
                             TRIGGER_MEM_BANK_REQ_FLD)) {
            ospi_stig_membank_req(s);
            ARRAY_FIELD_DP32(s->regs, FLASH_COMMAND_CTRL_MEM_REG,
                             TRIGGER_MEM_BANK_REQ_FLD, 0);
        }
    }
}

/* a STIG command, run now (also one HOLD held, 12.3.2.3.13) */
static void ospi_ti_stig_run(XlnxVersalOspi *s)
{
    ospi_stig_cmd_exec(s);
    set_irq(s, R_IRQ_STATUS_REG_STIG_REQ_INT_FLD_MASK);
    ARRAY_FIELD_DP32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_FLD, 0);
    ARRAY_FIELD_DP32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_STATUS_FLD, 0);
}

/* a STIG command HOLD keeps waiting (12.3.2.3.13) */
static bool ospi_ti_stig_held(XlnxVersalOspi *s)
{
    return s->ti_k3 &&
           ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD) &&
           ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_FLD) &&
           ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_STATUS_FLD);
}

static void flash_cmd_ctrl_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (s->ti_k3 && s->polling &&
        ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD) &&
        ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_FLD)) {
        /*
         * TI 12.3.2.3.11.1: in the auto-polling phase the opcode goes out
         * at once and the address, dummy and data parts are disabled (a
         * program-suspend command)
         */
        fifo8_reset(&s->tx_fifo);
        ospi_tx_fifo_push_opcode(s,
            ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_OPCODE_FLD),
            OSPI_EXT(EXT_STIG_OPCODE_FLD));
        ospi_update_cs_lines(s);
        ospi_flush_txfifo(s);
        ospi_disable_cs(s);
        fifo8_reset(&s->rx_fifo);
        set_irq(s, R_IRQ_STATUS_REG_STIG_REQ_INT_FLD_MASK);
        ARRAY_FIELD_DP32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_FLD, 0);
        return;
    }
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD) &&
        ARRAY_FIELD_EX32(s->regs, FLASH_CMD_CTRL_REG, CMD_EXEC_FLD)) {
        if (ospi_ti_hold(s)) {
            /*
             * TI 12.3.2.3.13: a HOLD set before a transfer begins holds it
             * right after it starts; the command runs when HOLD_PIN clears
             */
            ARRAY_FIELD_DP32(s->regs, FLASH_CMD_CTRL_REG,
                             CMD_EXEC_STATUS_FLD, 1);
            return;
        }
        ospi_ti_stig_run(s);
    }
}

static uint64_t ind_wr_dec_num_done(XlnxVersalOspi *s, uint64_t val)
{
    unsigned int done = ARRAY_FIELD_EX32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                                         NUM_IND_OPS_DONE_FLD);
    done--;
    done &= 0x3;
    val = FIELD_DP32(val, INDIRECT_WRITE_XFER_CTRL_REG,
                     NUM_IND_OPS_DONE_FLD, done);
    return val;
}

static bool ind_wr_clearing_op_done(XlnxVersalOspi *s, uint64_t new_val)
{
    bool set_in_reg = ARRAY_FIELD_EX32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG,
                                       IND_OPS_DONE_STATUS_FLD);
    bool set_in_new_val = FIELD_EX32(new_val, INDIRECT_WRITE_XFER_CTRL_REG,
                                     IND_OPS_DONE_STATUS_FLD);
    /* return true if clearing bit */
    return set_in_reg && !set_in_new_val;
}

static uint64_t ind_wr_xfer_ctrl_reg_pre_write(RegisterInfo *reg,
                                               uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (ind_wr_clearing_op_done(s, val)) {
        val = ind_wr_dec_num_done(s, val);
        /* TI: see ind_rd_xfer_ctrl_reg_pre_write() */
        if (s->ti_k3 && FIELD_EX32(val, INDIRECT_WRITE_XFER_CTRL_REG,
                                   NUM_IND_OPS_DONE_FLD)) {
            val = FIELD_DP32(val, INDIRECT_WRITE_XFER_CTRL_REG,
                             IND_OPS_DONE_STATUS_FLD, 1);
        }
    }
    return val;
}

static void ind_wr_xfer_ctrl_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (s->ind_write_disabled) {
        return;
    }

    if (ARRAY_FIELD_EX32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG, START_FLD)) {
        if (s->ti_k3) {
            ospi_ti_ind_wr_start(s);
        } else {
            ospi_ind_op_queue_up_wr(s);
            ospi_do_indirect_write(s);
        }
        ARRAY_FIELD_DP32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG, START_FLD, 0);
    }

    if (ARRAY_FIELD_EX32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG, CANCEL_FLD)) {
        ospi_ind_op_cancel(s->wr_ind_op);
        fifo8_reset(&s->tx_sram);
        s->wr_burst = false;
        ARRAY_FIELD_DP32(s->regs, INDIRECT_WRITE_XFER_CTRL_REG, CANCEL_FLD, 0);
    }
}

static uint64_t ind_wr_xfer_ctrl_reg_post_read(RegisterInfo *reg,
                                               uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    IndOp *op = s->wr_ind_op;

    /* Check if ind ops is ongoing */
    if (!ospi_ind_op_completed(&op[0])) {
        /* Check if two ind ops are queued */
        if (!ospi_ind_op_completed(&op[1])) {
            val = FIELD_DP32(val, INDIRECT_WRITE_XFER_CTRL_REG,
                             WR_QUEUED_FLD, 1);
        }
        val = FIELD_DP32(val, INDIRECT_WRITE_XFER_CTRL_REG, WR_STATUS_FLD, 1);
    }
    return val;
}

static uint64_t ind_rd_dec_num_done(XlnxVersalOspi *s, uint64_t val)
{
    unsigned int done = ARRAY_FIELD_EX32(s->regs, INDIRECT_READ_XFER_CTRL_REG,
                                         NUM_IND_OPS_DONE_FLD);
    done--;
    done &= 0x3;
    val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG,
                     NUM_IND_OPS_DONE_FLD, done);
    return val;
}

static uint64_t ind_rd_xfer_ctrl_reg_pre_write(RegisterInfo *reg,
                                               uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (s->ti_k3) {
        /*
         * TI: IND_OPS_DONE_STATUS is R/W1TC: a 0 written keeps it (Versal's
         * model clears it with any write, a start too); a 1 written counts
         * NUM_IND_OPS_DONE down (bit 5 written as 1 lowers it by one) and the status stays 1 while the count is not 0.
         * HW-VERIFY(mmc): IND_OPS_DONE_STATUS of the indirect read and write control registers reads 1 as long as NUM_IND_OPS_DONE is not 0, so each 1 written acknowledges one completed operation; TI: sheets 121/122 set the field on each completed indirect operation and clear it on a 1 written, and pair NUM_IND_OPS_DONE with that status field, the case of two completed operations is not spelled out; check: on a board queue two short indirect reads (0x47040060 bit 0 twice), drain both, write 20h once and read 0x47040060: 60h means the model is right, 40h that the status clears at once
         */
        uint32_t old = s->regs[R_INDIRECT_READ_XFER_CTRL_REG];
        unsigned int done = FIELD_EX32(old, INDIRECT_READ_XFER_CTRL_REG,
                                       NUM_IND_OPS_DONE_FLD);
        bool w1 = FIELD_EX32(val, INDIRECT_READ_XFER_CTRL_REG,
                             IND_OPS_DONE_STATUS_FLD);

        if (w1 && done) {
            done--;
        }
        val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG,
                         NUM_IND_OPS_DONE_FLD, done);
        val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG,
                         IND_OPS_DONE_STATUS_FLD,
                         w1 ? done != 0 :
                         FIELD_EX32(old, INDIRECT_READ_XFER_CTRL_REG,
                                    IND_OPS_DONE_STATUS_FLD));
        return val;
    }
    if (FIELD_EX32(val, INDIRECT_READ_XFER_CTRL_REG,
                   IND_OPS_DONE_STATUS_FLD)) {
        val = ind_rd_dec_num_done(s, val);
        val &= ~R_INDIRECT_READ_XFER_CTRL_REG_IND_OPS_DONE_STATUS_FLD_MASK;
    }
    return val;
}

static void ind_rd_xfer_ctrl_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (ARRAY_FIELD_EX32(s->regs, INDIRECT_READ_XFER_CTRL_REG, START_FLD)) {
        if (s->ti_k3) {
            ospi_ti_ind_rd_start(s);
        } else {
            ospi_ind_op_queue_up_rd(s);
            ospi_do_ind_read(s);
        }
        ARRAY_FIELD_DP32(s->regs, INDIRECT_READ_XFER_CTRL_REG, START_FLD, 0);
    }

    if (ARRAY_FIELD_EX32(s->regs, INDIRECT_READ_XFER_CTRL_REG, CANCEL_FLD)) {
        if (s->ti_k3) {
            ospi_ti_ind_rd_cancel(s);
        } else {
            ospi_ind_op_cancel(s->rd_ind_op);
            fifo8_reset(&s->rx_sram);
        }
        ARRAY_FIELD_DP32(s->regs, INDIRECT_READ_XFER_CTRL_REG, CANCEL_FLD, 0);
    }
}

static uint64_t ind_rd_xfer_ctrl_reg_post_read(RegisterInfo *reg,
                                               uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    IndOp *op = s->rd_ind_op;

    /* Check if ind ops is ongoing */
    if (!ospi_ind_op_completed(&op[0])) {
        /* Check if two ind ops are queued */
        if (!ospi_ind_op_completed(&op[1])) {
            val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG,
                             RD_QUEUED_FLD, 1);
        }
        val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG, RD_STATUS_FLD, 1);
    }
    if (s->ti_k3 && s->rd_bus_n == 2) {
        /* TI: two reads in storage until the bus has taken the first */
        val = FIELD_DP32(val, INDIRECT_READ_XFER_CTRL_REG, RD_QUEUED_FLD, 1);
    }
    return val;
}

static uint64_t config_reg_pre_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    s->ti_hold_released = ospi_ti_hold(s) &&
                          !FIELD_EX32(val, CONFIG_REG, HOLD_PIN_FLD);
    return val;
}

static void config_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    ospi_update_wp_pin(s);
    if (s->ti_k3) {
        ospi_ti_update_pins(s);
        if (s->ti_hold_released) {
            /* HOLD released: a held transfer goes on (12.3.2.3.13) */
            s->ti_hold_released = false;
            if (ospi_ti_stig_held(s)) {
                ospi_ti_stig_run(s);
            }
            ospi_ti_kick(s);
        }
        if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_LEGACY_IP_MODE_FLD)) {
            /* legacy mode bypasses the controllers: no polling phase */
            if (s->polling) {
                s->polling = false;
                timer_del(s->poll_timer);
            }
        } else if (s->leg_cs || !fifo8_is_empty(&s->leg_tx) ||
                   !fifo8_is_empty(&s->leg_rx)) {
            ospi_ti_legacy_stop(s);
        }
    }
}

/*
 * TI: IDLE is 0 while the SPI lines are in use past the access, and while
 * HOLD suspends an indirect transfer or a STIG command (12.3.2.3.13)
 */
static uint64_t config_reg_post_read(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (s->ti_k3 && (s->polling || s->leg_cs ||
                     (ospi_ti_hold(s) && !ospi_ind_op_all_completed(s)) ||
                     ospi_ti_stig_held(s))) {
        val = FIELD_DP32(val, CONFIG_REG, IDLE_FLD, 0);
    }
    return val;
}

static uint64_t sram_fill_reg_post_read(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    unsigned int wr = fifo8_num_used(&s->tx_sram);
    unsigned int rd = fifo8_num_used(&s->rx_sram);

    if (s->ti_k3) {
        /* TI: in SRAM locations (4 bytes) */
        wr = DIV_ROUND_UP(wr, TI_SRAM_LOC_BYTES) & 0xff;
        rd = DIV_ROUND_UP(rd, TI_SRAM_LOC_BYTES) & 0xff;
    }
    val = ((wr & 0xFFFF) << 16) | (rd & 0xFFFF);
    return val;
}

/*
 * TI's PHY DLLs ("ti-dll"; J784S4 TRM SPRUJ52E 12.3.2.3.16, sheets
 * 121/122 PHY_CONFIGURATION, PHY_MASTER_CONTROL, DLL_OBSERVABLE_*):
 * - PHY_MASTER_CONTROL BYPASS_MODE 1 (reset): master and target DLLs
 *   bypassed, no lock: DLL_OBSERVABLE_LOWER reads 0 (TI's reset).
 * - Master mode (BYPASS_MODE 0) with PHY_CONFIGURATION RESET 1 (out of
 *   reset; software drives it low, then high again to lock): DLL_LOCK and
 *   LOOPBACK_LOCK at once, LOCK_VALUE the INITIAL_DELAY the master starts
 *   from (no delay elements to count: a reading), LOCK_MODE the master's
 *   LOCK_MODE (full or half cycle), UNLOCK_COUNTER and INC/DEC 0.
 *   RESET 0 drops the lock.
 * - A write with RESYNC 1 loads the delay lines: DLL_OBSERVABLE_UPPER's
 *   TX/RX decoder outputs take TX/RX DLL DELAY (RX 0 with RX_DLL_BYPASS).
 *   RESYNC is write-only (W): it reads 0, so each write of 1 resyncs.
 */
/* HW-VERIFY(mmc): the OSPI PHY's master DLL locks at once when PHY_MASTER_CONTROL BYPASS_MODE is 0 and PHY_CONFIGURATION RESET goes 1: DLL_OBSERVABLE_LOWER (OSPI0 0x470400BC) then reads DLL_LOCK and LOOPBACK_LOCK set, LOCK_VALUE equal to PHY_MASTER_CONTROL's INITIAL_DELAY, UNLOCK_COUNTER and the INC/DEC fields 0; TI: TRM SPRUJ52E 12.3.2.3.16 and workbook sheets 121/122 give the fields; the lock time and the LOCK_VALUE a real delay line reaches are not stated (the model has no delay elements to count); check: U-Boot prompt on the EVM after `sf probe` with the OSPI PHY calibration enabled: `md.l 0x470400b4 3` (PHY_CONFIGURATION, PHY_MASTER_CONTROL, DLL_OBSERVABLE_LOWER): the model is right for software if the lock bits are set; compare LOCK_VALUE with INITIAL_DELAY (hardware reports the number of delay elements in a clock cycle, which calibration code may use) */
static void ospi_ti_dll_update(XlnxVersalOspi *s)
{
    uint32_t mc = s->regs[R_PHY_MASTER_CONTROL_REG];
    uint32_t pc = s->regs[R_PHY_CONFIGURATION_REG];
    uint32_t lo = 0;

    if (!FIELD_EX32(mc, PHY_MASTER_CONTROL_REG, PHY_MASTER_BYPASS_MODE_FLD) &&
        FIELD_EX32(pc, PHY_CONFIGURATION_REG, PHY_CONFIG_RESET_FLD)) {
        lo = FIELD_DP32(lo, DLL_OBSERVABLE_LOWER_REG,
                        DLL_OBSERVABLE_LOWER_DLL_LOCK_FLD, 1);
        lo = FIELD_DP32(lo, DLL_OBSERVABLE_LOWER_REG,
                        DLL_OBSERVABLE_LOWER_LOOPBACK_LOCK_FLD, 1);
        lo = FIELD_DP32(lo, DLL_OBSERVABLE_LOWER_REG,
                        DLL_OBSERVABLE_LOWER_LOCK_VALUE_FLD,
                        FIELD_EX32(mc, PHY_MASTER_CONTROL_REG,
                                   PHY_MASTER_INITIAL_DELAY_FLD));
        lo = FIELD_DP32(lo, DLL_OBSERVABLE_LOWER_REG,
                        DLL_OBSERVABLE_LOWER_LOCK_MODE_FLD,
                        FIELD_EX32(mc, PHY_MASTER_CONTROL_REG,
                                   PHY_MASTER_LOCK_MODE_FLD));
    }
    s->regs[R_DLL_OBSERVABLE_LOWER_REG] = lo;
}

static void phy_config_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    uint32_t up = 0;

    if (!s->ti_dll) {
        return;
    }
    if (FIELD_EX32(val, PHY_CONFIGURATION_REG, PHY_CONFIG_RESYNC_FLD)) {
        up = FIELD_DP32(up, DLL_OBSERVABLE_UPPER_REG,
                        DLL_OBSERVABLE_UPPER_TX_DECODER_OUTPUT_FLD,
                        FIELD_EX32(val, PHY_CONFIGURATION_REG,
                                   PHY_CONFIG_TX_DLL_DELAY_FLD));
        if (!FIELD_EX32(val, PHY_CONFIGURATION_REG,
                        PHY_CONFIG_RX_DLL_BYPASS_FLD)) {
            up = FIELD_DP32(up, DLL_OBSERVABLE_UPPER_REG,
                            DLL_OBSERVABLE__UPPER_RX_DECODER_OUTPUT_FLD,
                            FIELD_EX32(val, PHY_CONFIGURATION_REG,
                                       PHY_CONFIG_RX_DLL_DELAY_FLD));
        }
        s->regs[R_DLL_OBSERVABLE_UPPER_REG] = up;
        ARRAY_FIELD_DP32(s->regs, PHY_CONFIGURATION_REG,
                         PHY_CONFIG_RESYNC_FLD, 0);
    }
    ospi_ti_dll_update(s);
}

static void phy_master_ctrl_reg_post_write(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);

    if (s->ti_dll) {
        ospi_ti_dll_update(s);
    }
}

static uint64_t dll_obs_upper_reg_post_read(RegisterInfo *reg, uint64_t val)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(reg->opaque);
    uint32_t rx_dec_out;

    if (s->ti_dll) {
        return val;
    }

    rx_dec_out = FIELD_EX32(val, DLL_OBSERVABLE_UPPER_REG,
                            DLL_OBSERVABLE__UPPER_RX_DECODER_OUTPUT_FLD);

    if (rx_dec_out < MAX_RX_DEC_OUT) {
        ARRAY_FIELD_DP32(s->regs, DLL_OBSERVABLE_UPPER_REG,
                         DLL_OBSERVABLE__UPPER_RX_DECODER_OUTPUT_FLD,
                         rx_dec_out + 1);
    }

    return val;
}


static void xlnx_versal_ospi_reset(DeviceState *dev)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(dev);
    unsigned int i;

    for (i = 0; i < ARRAY_SIZE(s->regs_info); ++i) {
        register_reset(&s->regs_info[i]);
    }

    fifo8_reset(&s->rx_fifo);
    fifo8_reset(&s->tx_fifo);
    fifo8_reset(&s->rx_sram);
    fifo8_reset(&s->tx_sram);

    s->rd_ind_op[0].completed = true;
    s->rd_ind_op[1].completed = true;
    s->wr_ind_op[0].completed = true;
    s->wr_ind_op[1].completed = true;
    if (s->ti_dll) {
        ospi_ti_dll_update(s);
    } else {
        ARRAY_FIELD_DP32(s->regs, DLL_OBSERVABLE_LOWER_REG,
                         DLL_OBSERVABLE_LOWER_DLL_LOCK_FLD, 1);
        ARRAY_FIELD_DP32(s->regs, DLL_OBSERVABLE_LOWER_REG,
                         DLL_OBSERVABLE_LOWER_LOOPBACK_LOCK_FLD, 1);
    }
    s->regs[R_MODULE_ID_REG] = s->module_id;
    if (s->dac_at_reset) {
        s->dac_enable = true;
    }
    s->xip_active = false;
    ospi_update_wp_pin(s);
    if (s->ti_k3) {
        /* the module reset (TRM 12.3.2.1.3 MCU_FSS0_OSPI_RST) */
        s->polling = false;
        s->poll_n = 0;
        s->poll_ok = 0;
        s->poll_ahb_cs = false;
        s->poll_addr = 0;
        timer_del(s->poll_timer);
        s->rd_bus_n = 0;
        s->rd_bus_left[0] = 0;
        s->rd_bus_left[1] = 0;
        s->wr_burst = false;
        ospi_ti_legacy_stop(s);
        ospi_disable_cs(s);
        ospi_ti_update_pins(s);
        ospi_ti_update_dma(s);
        ospi_update_irq_line(s);
    }
}

/*
 * The module reset (TI K3: MCU_FSS0_OSPI_RST from the instance's LPSC):
 * the controller's registers, queues and lines as at power-on; the flash
 * on the SPI bus is outside the module and keeps its state.
 */
void xlnx_versal_ospi_module_reset(DeviceState *dev)
{
    xlnx_versal_ospi_reset(dev);
}

static RegisterAccessInfo ospi_regs_info[] = {
    {   .name = "CONFIG_REG",
        .addr = A_CONFIG_REG,
        .reset = 0x80780081,
        .ro = 0x9c000000,
        .pre_write = config_reg_pre_write,
        .post_write = config_reg_post_write,
        .post_read = config_reg_post_read,
    },{ .name = "DEV_INSTR_RD_CONFIG_REG",
        .addr = A_DEV_INSTR_RD_CONFIG_REG,
        .reset = 0x3,
        .ro = 0xe0ecc800,
    },{ .name = "DEV_INSTR_WR_CONFIG_REG",
        .addr = A_DEV_INSTR_WR_CONFIG_REG,
        .reset = 0x2,
        .ro = 0xe0fcce00,
    },{ .name = "DEV_DELAY_REG",
        .addr = A_DEV_DELAY_REG,
    },{ .name = "RD_DATA_CAPTURE_REG",
        .addr = A_RD_DATA_CAPTURE_REG,
        .reset = 0x1,
        .ro = 0xfff0fec0,
    },{ .name = "DEV_SIZE_CONFIG_REG",
        .addr = A_DEV_SIZE_CONFIG_REG,
        .reset = 0x101002,
        .ro = 0xe0000000,
    },{ .name = "SRAM_PARTITION_CFG_REG",
        .addr = A_SRAM_PARTITION_CFG_REG,
        .reset = 0x80,
        .ro = 0xffffff00,
    },{ .name = "IND_AHB_ADDR_TRIGGER_REG",
        .addr = A_IND_AHB_ADDR_TRIGGER_REG,
    },{ .name = "DMA_PERIPH_CONFIG_REG",
        .addr = A_DMA_PERIPH_CONFIG_REG,
        .ro = 0xfffff0f0,
    },{ .name = "REMAP_ADDR_REG",
        .addr = A_REMAP_ADDR_REG,
    },{ .name = "MODE_BIT_CONFIG_REG",
        .addr = A_MODE_BIT_CONFIG_REG,
        .reset = 0x200,
        .ro = 0xffff7800,
    },{ .name = "SRAM_FILL_REG",
        .addr = A_SRAM_FILL_REG,
        .ro = 0xffffffff,
        .post_read = sram_fill_reg_post_read,
    },{ .name = "TX_THRESH_REG",
        .addr = A_TX_THRESH_REG,
        .reset = 0x1,
        .ro = 0xffffffe0,
    },{ .name = "RX_THRESH_REG",
        .addr = A_RX_THRESH_REG,
        .reset = 0x1,
        .ro = 0xffffffe0,
    },{ .name = "WRITE_COMPLETION_CTRL_REG",
        .addr = A_WRITE_COMPLETION_CTRL_REG,
        .reset = 0x10005,
        .ro = 0x1800,
    },{ .name = "NO_OF_POLLS_BEF_EXP_REG",
        .addr = A_NO_OF_POLLS_BEF_EXP_REG,
        .reset = 0xffffffff,
    },{ .name = "IRQ_STATUS_REG",
        .addr = A_IRQ_STATUS_REG,
        .ro = 0xfff08000,
        .w1c = 0xf7fff,
    },{ .name = "IRQ_MASK_REG",
        .addr = A_IRQ_MASK_REG,
        .ro = 0xfff08000,
    },{ .name = "LOWER_WR_PROT_REG",
        .addr = A_LOWER_WR_PROT_REG,
    },{ .name = "UPPER_WR_PROT_REG",
        .addr = A_UPPER_WR_PROT_REG,
    },{ .name = "WR_PROT_CTRL_REG",
        .addr = A_WR_PROT_CTRL_REG,
        .ro = 0xfffffffc,
    },{ .name = "INDIRECT_READ_XFER_CTRL_REG",
        .addr = A_INDIRECT_READ_XFER_CTRL_REG,
        .ro = 0xffffffd4,
        .w1c = 0x08,
        .pre_write = ind_rd_xfer_ctrl_reg_pre_write,
        .post_write = ind_rd_xfer_ctrl_reg_post_write,
        .post_read = ind_rd_xfer_ctrl_reg_post_read,
    },{ .name = "INDIRECT_READ_XFER_WATERMARK_REG",
        .addr = A_INDIRECT_READ_XFER_WATERMARK_REG,
    },{ .name = "INDIRECT_READ_XFER_START_REG",
        .addr = A_INDIRECT_READ_XFER_START_REG,
    },{ .name = "INDIRECT_READ_XFER_NUM_BYTES_REG",
        .addr = A_INDIRECT_READ_XFER_NUM_BYTES_REG,
    },{ .name = "INDIRECT_WRITE_XFER_CTRL_REG",
        .addr = A_INDIRECT_WRITE_XFER_CTRL_REG,
        .ro = 0xffffffdc,
        .w1c = 0x20,
        .pre_write = ind_wr_xfer_ctrl_reg_pre_write,
        .post_write = ind_wr_xfer_ctrl_reg_post_write,
        .post_read = ind_wr_xfer_ctrl_reg_post_read,
    },{ .name = "INDIRECT_WRITE_XFER_WATERMARK_REG",
        .addr = A_INDIRECT_WRITE_XFER_WATERMARK_REG,
        .reset = 0xffffffff,
    },{ .name = "INDIRECT_WRITE_XFER_START_REG",
        .addr = A_INDIRECT_WRITE_XFER_START_REG,
    },{ .name = "INDIRECT_WRITE_XFER_NUM_BYTES_REG",
        .addr = A_INDIRECT_WRITE_XFER_NUM_BYTES_REG,
    },{ .name = "INDIRECT_TRIGGER_ADDR_RANGE_REG",
        .addr = A_INDIRECT_TRIGGER_ADDR_RANGE_REG,
        .reset = 0x4,
        .ro = 0xfffffff0,
    },{ .name = "FLASH_COMMAND_CTRL_MEM_REG",
        .addr = A_FLASH_COMMAND_CTRL_MEM_REG,
        .ro = 0xe008fffe,
        .post_write = flash_cmd_ctrl_mem_reg_post_write,
    },{ .name = "FLASH_CMD_CTRL_REG",
        .addr = A_FLASH_CMD_CTRL_REG,
        .ro = 0x7a,
        .post_write = flash_cmd_ctrl_reg_post_write,
    },{ .name = "FLASH_CMD_ADDR_REG",
        .addr = A_FLASH_CMD_ADDR_REG,
    },{ .name = "FLASH_RD_DATA_LOWER_REG",
        .addr = A_FLASH_RD_DATA_LOWER_REG,
        .ro = 0xffffffff,
    },{ .name = "FLASH_RD_DATA_UPPER_REG",
        .addr = A_FLASH_RD_DATA_UPPER_REG,
        .ro = 0xffffffff,
    },{ .name = "FLASH_WR_DATA_LOWER_REG",
        .addr = A_FLASH_WR_DATA_LOWER_REG,
    },{ .name = "FLASH_WR_DATA_UPPER_REG",
        .addr = A_FLASH_WR_DATA_UPPER_REG,
    },{ .name = "POLLING_FLASH_STATUS_REG",
        .addr = A_POLLING_FLASH_STATUS_REG,
        .ro = 0xfff0ffff,
    },{ .name = "PHY_CONFIGURATION_REG",
        .addr = A_PHY_CONFIGURATION_REG,
        .reset = 0x40000000,
        .ro = 0x1f80ff80,
        .post_write = phy_config_reg_post_write,
    },{ .name = "PHY_MASTER_CONTROL_REG",
        .addr = A_PHY_MASTER_CONTROL_REG,
        .reset = 0x800000,
        .ro = 0xfe08ff80,
        .post_write = phy_master_ctrl_reg_post_write,
    },{ .name = "DLL_OBSERVABLE_LOWER_REG",
        .addr = A_DLL_OBSERVABLE_LOWER_REG,
        .ro = 0xffffffff,
    },{ .name = "DLL_OBSERVABLE_UPPER_REG",
        .addr = A_DLL_OBSERVABLE_UPPER_REG,
        .ro = 0xffffffff,
        .post_read = dll_obs_upper_reg_post_read,
    },{ .name = "OPCODE_EXT_LOWER_REG",
        .addr = A_OPCODE_EXT_LOWER_REG,
        .reset = 0x13edfa00,
    },{ .name = "OPCODE_EXT_UPPER_REG",
        .addr = A_OPCODE_EXT_UPPER_REG,
        .reset = 0x6f90000,
        .ro = 0xffff,
    },{ .name = "MODULE_ID_REG",
        .addr = A_MODULE_ID_REG,
        .reset = 0x300,
        .ro = 0xffffffff,
    }
};

/* Return dev-obj from reg-region created by register_init_block32 */
static XlnxVersalOspi *xilinx_ospi_of_mr(void *opaque)
{
    RegisterInfoArray *reg_array = REGISTER_ARRAY(opaque);

    return XILINX_VERSAL_OSPI(register_array_get_owner(reg_array));
}

static void ospi_write(void *opaque, hwaddr addr, uint64_t value,
        unsigned int size)
{
    XlnxVersalOspi *s = xilinx_ospi_of_mr(opaque);

    register_write_memory(opaque, addr, value, size);
    if (s->ti_k3) {
        ospi_ti_legacy_irqs(s);
        ospi_ti_update_dma(s);
    }
    ospi_update_irq_line(s);
}

static const MemoryRegionOps ospi_ops = {
    .read = register_read_memory,
    .write = ospi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* HW-VERIFY(mmc): a byte or halfword access to the OSPI configuration registers is refused with a bus error (MEMTX_DECODE_ERROR: a synchronous external abort on the A72 or a data abort on the R5F), the register unchanged and a read returning nothing; TI: TRM 12.3.2.3.1.2 says only that the configuration port takes 32-bit accesses, what a narrower one does (ignored, error response, abort) is silent; check: from U-Boot on the A72 mb.b 0x47040004 0x55 (or md.b 0x47040004 1): a "Synchronous Abort" means the model is right, a return with 0x47040004 unchanged (md.l) means narrow accesses are ignored */
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static uint64_t ospi_indac_read(void *opaque, unsigned int size)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);
    uint64_t ret = ospi_rx_sram_read(s, size);

    if (!ospi_ind_op_completed(s->rd_ind_op)) {
        ospi_do_ind_read(s);
    }
    return ret;
}

static void ospi_indac_write(void *opaque, uint64_t value, unsigned int size)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    g_assert(!s->ind_write_disabled);

    if (!ospi_ind_op_completed(s->wr_ind_op)) {
        ospi_tx_sram_write(s, value, size);
        ospi_do_indirect_write(s);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
            "OSPI wr into indac area while no ongoing indac wr\n");
    }
}

static bool is_inside_indac_range(XlnxVersalOspi *s, hwaddr addr)
{
    uint32_t range_start;
    uint32_t range_end;

    /* Versal: with its DMA the whole window is the trigger range */
    if (!s->ti_k3 && ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DMA_IF_FLD)) {
        return true;
    }

    range_start = s->regs[R_IND_AHB_ADDR_TRIGGER_REG];
    range_end = range_start +
                (1 << ARRAY_FIELD_EX32(s->regs,
                                       INDIRECT_TRIGGER_ADDR_RANGE_REG,
                                       IND_RANGE_WIDTH_FLD));

    addr += s->regs[R_IND_AHB_ADDR_TRIGGER_REG] & 0xF0000000;

    return addr >= range_start && addr < range_end;
}

static bool ospi_is_indac_active(XlnxVersalOspi *s)
{
    /*
     * When dac and indac cannot be active at the same time,
     * return true when dac is disabled.
     */
    return s->dac_with_indac || !s->dac_enable;
}

/*
 * With "indac-busy-only", the indirect trigger range only takes accesses
 * while an indirect transfer is queued or its data is still in the SRAM;
 * otherwise the access is a direct one. TI's K3 driver puts the trigger
 * range at offset 0 of the data window, where its direct reads go too.
 */
/* HW-VERIFY(mmc): an access inside the OSPI's indirect trigger range (IND_AHB_ADDR_TRIGGER at 0x4704001C and INDIRECT_TRIGGER_ADDR_RANGE at 0x47040080 for OSPI0, which TI's drivers set to offset 0 of the data window at 0x5_0000_0000) is an indirect access only while an indirect read or write is queued or indirect read data is still in the SRAM, and otherwise a direct access to the flash; TI: not established in this pass (docs/j784s4/blocks/ospi-fss/model.md: the TRM's exact rule was not read; TI's dts gives cdns,trigger-address = 0 and TI's drivers read flash offset 0 directly through the same window); check: U-Boot prompt on the EVM after sf probe, no transfer running: md.b 0x500000000 0x10, then sf read 0x82000000 0 0x10 and md.b 0x82000000 0x10: the same 16 bytes (the start of tiboot3.bin) mean the model is right; a bus error or other data means a direct read never reaches the trigger range */
static bool ospi_indac_rd_busy(XlnxVersalOspi *s)
{
    return !s->indac_busy_only || !ospi_ind_op_completed(s->rd_ind_op) ||
           !fifo8_is_empty(&s->rx_sram);
}

static bool ospi_indac_wr_busy(XlnxVersalOspi *s)
{
    return !s->indac_busy_only || !ospi_ind_op_completed(s->wr_ind_op);
}

/*
 * TI 12.3.2.3.10.1 / 12.3.2.3.10.2: of a burst across the edge of the
 * trigger range, the elements inside go to the indirect controller and
 * the rest to the direct one. The data bus is 32 bits (12.3.2.3.1.1): an
 * 8-byte access whose two words lie on either side of the edge is taken
 * as two word elements.
 */
static bool ospi_ti_split_at_edge(XlnxVersalOspi *s, hwaddr addr,
                                  unsigned int size)
{
    return s->ti_k3 && size == 8 &&
           is_inside_indac_range(s, addr) !=
           is_inside_indac_range(s, addr + 4);
}

static MemTxResult ospi_dac_read(void *opaque, hwaddr addr, uint64_t *data,
                                 unsigned int size, MemTxAttrs attrs)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    *data = 0;
    if (ospi_ti_legacy(s)) {
        if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
            *data = ospi_ti_legacy_read(s, size);
        }
        return MEMTX_OK;
    }
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
        if (ospi_ti_split_at_edge(s, addr, size)) {
            uint64_t lo = 0, hi = 0;
            MemTxResult r;

            r = ospi_dac_read(opaque, addr, &lo, 4, attrs);
            r |= ospi_dac_read(opaque, addr + 4, &hi, 4, attrs);
            *data = (lo & 0xffffffffULL) | hi << 32;
            return r;
        }
        if (ospi_is_indac_active(s) &&
            is_inside_indac_range(s, addr) && ospi_indac_rd_busy(s)) {
            if (s->ti_k3) {
                *data = ospi_ti_indac_read(s, size);
                ospi_ti_update_dma(s);
                ospi_update_irq_line(s);
                return MEMTX_OK;
            }
            *data = ospi_indac_read(s, size);
            return MEMTX_OK;
        }
        if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DIR_ACC_CTLR_FLD)
            && s->dac_enable) {
            if (ARRAY_FIELD_EX32(s->regs,
                                 CONFIG_REG, ENB_AHB_ADDR_REMAP_FLD)) {
                addr += s->regs[R_REMAP_ADDR_REG];
            }
            *data = ospi_do_dac_read(opaque, addr, size);
            return MEMTX_OK;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "OSPI AHB rd while DAC disabled\n");
            /* TI: neither controller takes it: an error response */
            return s->ti_k3 ? MEMTX_ERROR : MEMTX_OK;
        }
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "OSPI AHB rd while OSPI disabled\n");
    }

    return MEMTX_OK;
}

static MemTxResult ospi_dac_write(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned int size, MemTxAttrs attrs)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    if (ospi_ti_legacy(s)) {
        if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
            ospi_ti_legacy_write(s, value, size);
        }
        return MEMTX_OK;
    }
    if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_SPI_FLD)) {
        if (ospi_ti_split_at_edge(s, addr, size)) {
            MemTxResult r;

            r = ospi_dac_write(opaque, addr, value & 0xffffffffULL, 4, attrs);
            r |= ospi_dac_write(opaque, addr + 4, value >> 32, 4, attrs);
            return r;
        }
        if (ospi_is_indac_active(s) &&
            !s->ind_write_disabled &&
            is_inside_indac_range(s, addr) && ospi_indac_wr_busy(s)) {
            if (s->ti_k3) {
                ospi_ti_indac_write(s, value, size);
                ospi_ti_update_dma(s);
                ospi_update_irq_line(s);
                return MEMTX_OK;
            }
            ospi_indac_write(s, value, size);
            return MEMTX_OK;
        }
        if (ARRAY_FIELD_EX32(s->regs, CONFIG_REG, ENB_DIR_ACC_CTLR_FLD) &&
            s->dac_enable) {
            if (ARRAY_FIELD_EX32(s->regs,
                                 CONFIG_REG, ENB_AHB_ADDR_REMAP_FLD)) {
                addr += s->regs[R_REMAP_ADDR_REG];
            }
            /* Check if addr is write protected */
            if (ARRAY_FIELD_EX32(s->regs, WR_PROT_CTRL_REG, ENB_FLD) &&
                ospi_is_write_protected(s, addr)) {
                set_irq(s, R_IRQ_STATUS_REG_PROT_WR_ATTEMPT_FLD_MASK);
                ospi_update_irq_line(s);
                qemu_log_mask(LOG_GUEST_ERROR,
                              "OSPI writing into write protected area\n");
                /* TI: the AHB access gets an error response */
                return s->ti_k3 ? MEMTX_ERROR : MEMTX_OK;
            }
            ospi_do_dac_write(opaque, addr, value, size);
            if (s->ti_k3) {
                ospi_update_irq_line(s);
            }
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "OSPI AHB wr while DAC disabled\n");
            return s->ti_k3 ? MEMTX_ERROR : MEMTX_OK;
        }
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "OSPI AHB wr while OSPI disabled\n");
    }
    return MEMTX_OK;
}

/*
 * The data window takes 1, 2, 4 and 8-byte accesses: Arm64's
 * memcpy_fromio() and memcpy_toio() use 8-byte accesses and single bytes
 * for the ends. Each access is one flash command.
 */
static const MemoryRegionOps ospi_dac_ops = {
    .read_with_attrs = ospi_dac_read,
    .write_with_attrs = ospi_dac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
};

static void ospi_update_dac_status(void *opaque, int n, int level)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(opaque);

    s->dac_enable = level;
}

static void xlnx_versal_ospi_realize(DeviceState *dev, Error **errp)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    s->num_cs = 4;
    s->spi = ssi_create_bus(dev, "spi0");
    s->cs_lines = g_new0(qemu_irq, s->num_cs);
    for (int i = 0; i < s->num_cs; ++i) {
        sysbus_init_irq(sbd, &s->cs_lines[i]);
    }

    if (!s->dac_size) {
        error_setg(errp, "dac-size must not be 0");
        return;
    }
    memory_region_set_size(&s->iomem_dac, s->dac_size);
    if (s->dac_at_reset) {
        s->dac_enable = true;
    }

    fifo8_create(&s->rx_fifo, RXFF_SZ);
    fifo8_create(&s->tx_fifo, TXFF_SZ);
    fifo8_create(&s->rx_sram, RXFF_SZ);
    fifo8_create(&s->tx_sram, TXFF_SZ);
    fifo8_create(&s->leg_tx, TI_LEGACY_FIFO);
    fifo8_create(&s->leg_rx, TI_LEGACY_FIFO);
    s->poll_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ospi_ti_poll_timer, s);
    s->leg_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ospi_ti_legacy_timer, s);
    s->leg_off_cs = UINT32_MAX;
}

static void xlnx_versal_ospi_init(Object *obj)
{
    XlnxVersalOspi *s = XILINX_VERSAL_OSPI(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    DeviceState *dev = DEVICE(obj);
    RegisterInfoArray *reg_array;

    memory_region_init(&s->iomem, obj, TYPE_XILINX_VERSAL_OSPI,
                       XILINX_VERSAL_OSPI_R_MAX * 4);
    reg_array =
        register_init_block32(DEVICE(obj), ospi_regs_info,
                              ARRAY_SIZE(ospi_regs_info),
                              s->regs_info, s->regs,
                              &ospi_ops,
                              XILINX_VERSAL_OSPI_ERR_DEBUG,
                              XILINX_VERSAL_OSPI_R_MAX * 4);
    memory_region_add_subregion(&s->iomem, 0x0, &reg_array->mem);
    sysbus_init_mmio(sbd, &s->iomem);

    /* Sized to the "dac-size" property at realize */
    memory_region_init_io(&s->iomem_dac, obj, &ospi_dac_ops, s,
                          TYPE_XILINX_VERSAL_OSPI "-dac", 0x20000000);
    sysbus_init_mmio(sbd, &s->iomem_dac);
    /*
     * The OSPI DMA reads flash data through the OSPI linear address space (the
     * iomem_dac region), because of this the reentrancy guard needs to be
     * disabled.
     */
    s->iomem_dac.disable_reentrancy_guard = true;

    sysbus_init_irq(sbd, &s->irq);
    /* TI ("ti-k3"): the flash's WP#, low while CONFIG WR_PROT_FLASH is 1 */
    qdev_init_gpio_out_named(dev, &s->wp_out, "wp-out", 1);
    /* TI ("ti-k3"): see the QEMU interface in the header */
    qdev_init_gpio_out_named(dev, s->dma_req, "dma-req", 2);
    qdev_init_gpio_out_named(dev, s->reset_out, "reset-out",
                             TI_OSPI_RESET_OUTS);
    qdev_init_gpio_out_named(dev, s->reset_dq3, "reset-dq3",
                             TI_OSPI_RESET_OUTS);
    qdev_init_gpio_out_named(dev, &s->hold_out, "hold-out", 1);
    qdev_init_gpio_in_named(dev, ospi_ti_ss_in, "ss-in", 1);
    qdev_init_gpio_in_named(dev, ospi_ti_ecc_fail, "ecc-fail", 1);
    /* TI ("ti-k3"): OSPI_RCLK; the next poll or byte takes a new rate */
    s->rclk = qdev_init_clock_in(dev, "rclk", NULL, NULL, 0);

    object_property_add_link(obj, "dma-src", TYPE_XLNX_CSU_DMA,
                             (Object **)&s->dma_src,
                             object_property_allow_set_link,
                             OBJ_PROP_LINK_STRONG);

    qdev_init_gpio_in_named(dev, ospi_update_dac_status, "ospi-mux-sel", 1);
}

static const VMStateDescription vmstate_ind_op = {
    .name = "OSPIIndOp",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(flash_addr, IndOp),
        VMSTATE_UINT32(num_bytes, IndOp),
        VMSTATE_UINT32(done_bytes, IndOp),
        VMSTATE_BOOL(completed, IndOp),
        VMSTATE_END_OF_LIST()
    }
};

static bool ospi_ti_k3_needed(void *opaque)
{
    return XILINX_VERSAL_OSPI(opaque)->ti_k3;
}

static const VMStateDescription vmstate_ospi_ti_k3 = {
    .name = TYPE_XILINX_VERSAL_OSPI "/ti-k3",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ospi_ti_k3_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(xip_active, XlnxVersalOspi),
        VMSTATE_END_OF_LIST(),
    }
};

/*
 * TI: the state of the functions in virtual time. Not named
 * ".../ti-k3-<x>": a subsection whose name starts with a sibling's name
 * is taken for that sibling's child on load (vmstate_subsection_load()).
 */
static const VMStateDescription vmstate_ospi_ti_k3_time = {
    .name = TYPE_XILINX_VERSAL_OSPI "/k3-time",
    .version_id = 3,
    .minimum_version_id = 1,
    .needed = ospi_ti_k3_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(poll_timer, XlnxVersalOspi),
        VMSTATE_BOOL(polling, XlnxVersalOspi),
        VMSTATE_BOOL(poll_ahb_cs, XlnxVersalOspi),
        VMSTATE_UINT32(poll_n, XlnxVersalOspi),
        VMSTATE_UINT32(poll_ok, XlnxVersalOspi),
        VMSTATE_UINT64(poll_addr, XlnxVersalOspi),
        VMSTATE_UINT8(rd_bus_n, XlnxVersalOspi),
        VMSTATE_UINT32_ARRAY(rd_bus_left, XlnxVersalOspi, 2),
        VMSTATE_BOOL(wr_burst, XlnxVersalOspi),
        VMSTATE_FIFO8(leg_tx, XlnxVersalOspi),
        VMSTATE_FIFO8(leg_rx, XlnxVersalOspi),
        VMSTATE_TIMER_PTR(leg_timer, XlnxVersalOspi),
        VMSTATE_BOOL(leg_cs, XlnxVersalOspi),
        VMSTATE_CLOCK_V(rclk, XlnxVersalOspi, 2),
        VMSTATE_INT64_V(leg_off_ns, XlnxVersalOspi, 3),
        VMSTATE_UINT32_V(leg_off_cs, XlnxVersalOspi, 3),
        VMSTATE_END_OF_LIST(),
    }
};

static const VMStateDescription vmstate_xlnx_versal_ospi = {
    .name = TYPE_XILINX_VERSAL_OSPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_FIFO8(rx_fifo, XlnxVersalOspi),
        VMSTATE_FIFO8(tx_fifo, XlnxVersalOspi),
        VMSTATE_FIFO8(rx_sram, XlnxVersalOspi),
        VMSTATE_FIFO8(tx_sram, XlnxVersalOspi),
        VMSTATE_BOOL(ind_write_disabled, XlnxVersalOspi),
        VMSTATE_BOOL(dac_with_indac, XlnxVersalOspi),
        VMSTATE_BOOL(dac_enable, XlnxVersalOspi),
        VMSTATE_BOOL(src_dma_inprog, XlnxVersalOspi),
        VMSTATE_STRUCT_ARRAY(rd_ind_op, XlnxVersalOspi, 2, 1,
                             vmstate_ind_op, IndOp),
        VMSTATE_STRUCT_ARRAY(wr_ind_op, XlnxVersalOspi, 2, 1,
                             vmstate_ind_op, IndOp),
        VMSTATE_UINT32_ARRAY(regs, XlnxVersalOspi, XILINX_VERSAL_OSPI_R_MAX),
        VMSTATE_UINT8_ARRAY(stig_membank, XlnxVersalOspi, 512),
        VMSTATE_END_OF_LIST(),
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ospi_ti_k3,
        &vmstate_ospi_ti_k3_time,
        NULL
    }
};

static const Property xlnx_versal_ospi_properties[] = {
    DEFINE_PROP_BOOL("dac-with-indac", XlnxVersalOspi, dac_with_indac, false),
    DEFINE_PROP_BOOL("indac-write-disabled", XlnxVersalOspi,
                     ind_write_disabled, false),
    DEFINE_PROP_UINT64("dac-size", XlnxVersalOspi, dac_size, 0x20000000),
    DEFINE_PROP_BOOL("dac-at-reset", XlnxVersalOspi, dac_at_reset, false),
    DEFINE_PROP_BOOL("indac-busy-only", XlnxVersalOspi, indac_busy_only,
                     false),
    DEFINE_PROP_UINT32("module-id", XlnxVersalOspi, module_id, 0x300),
    DEFINE_PROP_BOOL("dummy-cycles", XlnxVersalOspi, dummy_cycles, false),
    /* TI's PHY DLL lock and decoder outputs (ospi_ti_dll_update) */
    DEFINE_PROP_BOOL("ti-dll", XlnxVersalOspi, ti_dll, false),
    DEFINE_PROP_BOOL("ti-k3", XlnxVersalOspi, ti_k3, false),
    /* TI: OSPI_RCLK with no "rclk" input (TI's dts: 166 666 666 Hz) */
    DEFINE_PROP_UINT32("ref-clk-hz", XlnxVersalOspi, ref_clk_hz, 166666666),
    DEFINE_PROP_BOOL("dual-opcode", XlnxVersalOspi, dual_opcode, false),
};

static void xlnx_versal_ospi_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, xlnx_versal_ospi_reset);
    dc->realize = xlnx_versal_ospi_realize;
    dc->vmsd = &vmstate_xlnx_versal_ospi;
    device_class_set_props(dc, xlnx_versal_ospi_properties);
}

static const TypeInfo xlnx_versal_ospi_info = {
    .name          = TYPE_XILINX_VERSAL_OSPI,
    .parent        = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(XlnxVersalOspi),
    .class_init    = xlnx_versal_ospi_class_init,
    .instance_init = xlnx_versal_ospi_init,
};

static void xlnx_versal_ospi_register_types(void)
{
    type_register_static(&xlnx_versal_ospi_info);
}

type_init(xlnx_versal_ospi_register_types)
