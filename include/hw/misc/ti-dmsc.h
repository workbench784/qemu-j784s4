/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * TI DMSC emulator device (minimal TISCI service)
 *
 * This device links to a TI SEC_PROXY instance and provides the minimal
 * DMSC/TISCI request/response handler.
 */

#ifndef HW_MISC_TI_DMSC_H
#define HW_MISC_TI_DMSC_H

#include "qemu/compiler.h"
#include "hw/core/qdev.h"
#include "hw/misc/ti-sec-proxy.h"
#include "hw/misc/ti-dmsc-soc.h"
#include "hw/intc/ti-k3-intr.h"
#include "hw/intc/ti-k3-inta.h"
#include "hw/dma/ti-k3-ringacc.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/misc/ti-k3-psc.h"
#include "qemu/bitmap.h"
#include "qemu/queue.h"
#include "system/memory.h"

#define TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF 0

/** Used by TISCI_MSG_SET_DEVICE to disable device but keep in retention. */
#define TISCI_MSG_VALUE_DEVICE_SW_STATE_RETENTION 1

/** Used by TISCI_MSG_SET_DEVICE to turn device on for usage. */
#define TISCI_MSG_VALUE_DEVICE_SW_STATE_ON 2

/* Device is off in TISCI_MSG_GET_DEVICE response. */
#define TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF 0

/* Device is on in TISCI_MSG_GET_DEVICE response. */
#define TISCI_MSG_VALUE_DEVICE_HW_STATE_ON 1

/*
 * Device is changing state. The state may remain until dependent hardware,
 * e.g. pending IRQ handshakes, allows to complete the transition.
 */
#define TISCI_MSG_VALUE_DEVICE_HW_STATE_TRANS 2

/* SET_DEVICE flags: wake source, reset isolation, exclusive claim. */
#define TISCI_MSG_FLAG_DEVICE_WAKE_ENABLED BIT(8)
#define TISCI_MSG_FLAG_DEVICE_RESET_ISO BIT(9)
#define TISCI_MSG_FLAG_DEVICE_EXCLUSIVE BIT(10)
/* TISCI pm/clocks.html: SET_CLOCK, SET_FREQ */
#define TISCI_MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE BIT(9)

/* SET_CLOCK request states and GET_CLOCK current states. */
#define TISCI_MSG_VALUE_CLOCK_SW_STATE_UNREQ 0
#define TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO 1
#define TISCI_MSG_VALUE_CLOCK_SW_STATE_REQ 2
#define TISCI_MSG_VALUE_CLOCK_HW_STATE_NOT_READY 0
#define TISCI_MSG_VALUE_CLOCK_HW_STATE_READY 1

/* An 8-bit clock, parent or count field of 255 means: see the 32-bit one. */
#define TISCI_MSG_CLK_ID_EXT 255

/** DMSC(Secure): Device Management and Security Control */
#define TISCI_HOST_ID_DMSC (0U)
/** MAIN_0_R5_0(Secure): Cortex R5_0 context 0 on Main island(BOOT) */
#define TISCI_HOST_ID_MAIN_0_R5_0 (35U)
/** MAIN_0_R5_1(Non Secure): Cortex R5_0 context 1 on Main island */
#define TISCI_HOST_ID_MAIN_0_R5_1 (36U)
/** MAIN_0_R5_2(Secure): Cortex R5_0 context 2 on Main island */
#define TISCI_HOST_ID_MAIN_0_R5_2 (37U)
/** MAIN_0_R5_3(Non Secure): Cortex R5_0 context 3 on Main island */
#define TISCI_HOST_ID_MAIN_0_R5_3 (38U)
/** A53_0(Secure): Cortex a53 context 0 on Main island */
#define TISCI_HOST_ID_A53_0 (10U)
/** A53_1(Secure): Cortex A53 context 1 on Main island */
#define TISCI_HOST_ID_A53_1 (11U)
/** A53_2(Non Secure): Cortex A53 context 2 on Main island */
#define TISCI_HOST_ID_A53_2 (12U)
/** A53_3(Non Secure): Cortex A53 context 3 on Main island */
#define TISCI_HOST_ID_A53_3 (13U)
/** M4_0(Non Secure): M4 */
#define TISCI_HOST_ID_M4_0 (30U)
/** MAIN_1_R5_0(Secure): Cortex R5_1 context 0 on Main island */
#define TISCI_HOST_ID_MAIN_1_R5_0 (40U)
/** MAIN_1_R5_1(Non Secure): Cortex R5_1 context 1 on Main island */
#define TISCI_HOST_ID_MAIN_1_R5_1 (41U)
/** MAIN_1_R5_2(Secure): Cortex R5_1 context 2 on Main island */
#define TISCI_HOST_ID_MAIN_1_R5_2 (42U)
/** MAIN_1_R5_3(Non Secure): Cortex R5_1 context 3 on Main island */
#define TISCI_HOST_ID_MAIN_1_R5_3 (43U)
/** A53_4(Non Secure): Cortex A53 context 1 on Main island */
#define TISCI_HOST_ID_A53_4 (14U)
/** ICSSG_0(Non Secure): ICSSG context 0 on Main island */
#define TISCI_HOST_ID_ICSSG_0 (50U)
/** ICSSG_1(Non Secure): ICSSG context 1 on Main island */
#define TISCI_HOST_ID_ICSSG_1 (51U)

/* Catch-all host for board-config resource assignments. */
#define TISCI_HOST_ID_ALL (128U)

/** Number of unique hosts on the SoC */
#define TISCI_HOST_ID_CNT (17U)

#define TISCI_DEV_ADC0 0U
#define TISCI_DEV_CMP_EVENT_INTROUTER0 1U
#define TISCI_DEV_DBGSUSPENDROUTER0 2U
#define TISCI_DEV_MAIN_GPIOMUX_INTROUTER0 3U
#define TISCI_DEV_MCU_MCU_GPIOMUX_INTROUTER0 5U
#define TISCI_DEV_TIMESYNC_EVENT_INTROUTER0 6U
#define TISCI_DEV_MCU_M4FSS0 7U
#define TISCI_DEV_MCU_M4FSS0_CBASS_0 8U
#define TISCI_DEV_MCU_M4FSS0_CORE0 9U
#define TISCI_DEV_CPSW0 13U
#define TISCI_DEV_CPT2_AGGR0 14U
#define TISCI_DEV_STM0 15U
#define TISCI_DEV_DCC0 16U
#define TISCI_DEV_DCC1 17U
#define TISCI_DEV_DCC2 18U
#define TISCI_DEV_DCC3 19U
#define TISCI_DEV_DCC4 20U
#define TISCI_DEV_DCC5 21U
#define TISCI_DEV_DMSC0 22U
#define TISCI_DEV_MCU_DCC0 23U
#define TISCI_DEV_DEBUGSS_WRAP0 24U
#define TISCI_DEV_DMASS0 25U
#define TISCI_DEV_DMASS0_BCDMA_0 26U
#define TISCI_DEV_DMASS0_CBASS_0 27U
#define TISCI_DEV_DMASS0_INTAGGR_0 28U
#define TISCI_DEV_DMASS0_IPCSS_0 29U
#define TISCI_DEV_DMASS0_PKTDMA_0 30U
#define TISCI_DEV_DMASS0_RINGACC_0 33U
#define TISCI_DEV_MCU_TIMER0 35U
#define TISCI_DEV_TIMER0 36U
#define TISCI_DEV_TIMER1 37U
#define TISCI_DEV_TIMER2 38U
#define TISCI_DEV_TIMER3 39U
#define TISCI_DEV_TIMER4 40U
#define TISCI_DEV_TIMER5 41U
#define TISCI_DEV_TIMER6 42U
#define TISCI_DEV_TIMER7 43U
#define TISCI_DEV_TIMER8 44U
#define TISCI_DEV_TIMER9 45U
#define TISCI_DEV_TIMER10 46U
#define TISCI_DEV_TIMER11 47U
#define TISCI_DEV_MCU_TIMER1 48U
#define TISCI_DEV_MCU_TIMER2 49U
#define TISCI_DEV_MCU_TIMER3 50U
#define TISCI_DEV_ECAP0 51U
#define TISCI_DEV_ECAP1 52U
#define TISCI_DEV_ECAP2 53U
#define TISCI_DEV_ELM0 54U
#define TISCI_DEV_EMIF_DATA_0_VD 55U
#define TISCI_DEV_MMCSD0 57U
#define TISCI_DEV_MMCSD1 58U
#define TISCI_DEV_EQEP0 59U
#define TISCI_DEV_EQEP1 60U
#define TISCI_DEV_GTC0 61U
#define TISCI_DEV_EQEP2 62U
#define TISCI_DEV_ESM0 63U
#define TISCI_DEV_MCU_ESM0 64U
#define TISCI_DEV_FSIRX0 65U
#define TISCI_DEV_FSIRX1 66U
#define TISCI_DEV_FSIRX2 67U
#define TISCI_DEV_FSIRX3 68U
#define TISCI_DEV_FSIRX4 69U
#define TISCI_DEV_FSIRX5 70U
#define TISCI_DEV_FSITX0 71U
#define TISCI_DEV_FSITX1 72U
#define TISCI_DEV_FSS0 73U
#define TISCI_DEV_FSS0_FSAS_0 74U
#define TISCI_DEV_FSS0_OSPI_0 75U
#define TISCI_DEV_GICSS0 76U
#define TISCI_DEV_GPIO0 77U
#define TISCI_DEV_GPIO1 78U
#define TISCI_DEV_MCU_GPIO0 79U
#define TISCI_DEV_GPMC0 80U
#define TISCI_DEV_PRU_ICSSG0 81U
#define TISCI_DEV_PRU_ICSSG1 82U
#define TISCI_DEV_LED0 83U
#define TISCI_DEV_CPTS0 84U
#define TISCI_DEV_DDPA0 85U
#define TISCI_DEV_EPWM0 86U
#define TISCI_DEV_EPWM1 87U
#define TISCI_DEV_EPWM2 88U
#define TISCI_DEV_EPWM3 89U
#define TISCI_DEV_EPWM4 90U
#define TISCI_DEV_EPWM5 91U
#define TISCI_DEV_EPWM6 92U
#define TISCI_DEV_EPWM7 93U
#define TISCI_DEV_EPWM8 94U
#define TISCI_DEV_VTM0 95U
#define TISCI_DEV_MAILBOX0 96U
#define TISCI_DEV_MAIN2MCU_VD 97U
#define TISCI_DEV_MCAN0 98U
#define TISCI_DEV_MCAN1 99U
#define TISCI_DEV_MCU_MCRC64_0 100U
#define TISCI_DEV_MCU2MAIN_VD 101U
#define TISCI_DEV_I2C0 102U
#define TISCI_DEV_I2C1 103U
#define TISCI_DEV_I2C2 104U
#define TISCI_DEV_I2C3 105U
#define TISCI_DEV_MCU_I2C0 106U
#define TISCI_DEV_MCU_I2C1 107U
#define TISCI_DEV_PCIE0 114U
#define TISCI_DEV_R5FSS0 119U
#define TISCI_DEV_R5FSS1 120U
#define TISCI_DEV_R5FSS0_CORE0 121U
#define TISCI_DEV_R5FSS0_CORE1 122U
#define TISCI_DEV_R5FSS1_CORE0 123U
#define TISCI_DEV_R5FSS1_CORE1 124U
#define TISCI_DEV_RTI0 125U
#define TISCI_DEV_RTI1 126U
#define TISCI_DEV_RTI8 127U
#define TISCI_DEV_RTI9 128U
#define TISCI_DEV_RTI10 130U
#define TISCI_DEV_RTI11 131U
#define TISCI_DEV_MCU_RTI0 132U
#define TISCI_DEV_SA2_UL0 133U
#define TISCI_DEV_COMPUTE_CLUSTER0 134U
#define TISCI_DEV_A53SS0_CORE_0 135U
#define TISCI_DEV_A53SS0_CORE_1 136U
#define TISCI_DEV_A53SS0 137U
#define TISCI_DEV_DDR16SS0 138U
#define TISCI_DEV_PSC0 139U
#define TISCI_DEV_MCU_PSC0 140U
#define TISCI_DEV_MCSPI0 141U
#define TISCI_DEV_MCSPI1 142U
#define TISCI_DEV_MCSPI2 143U
#define TISCI_DEV_MCSPI3 144U
#define TISCI_DEV_MCSPI4 145U
#define TISCI_DEV_UART0 146U
#define TISCI_DEV_MCU_MCSPI0 147U
#define TISCI_DEV_MCU_MCSPI1 148U
#define TISCI_DEV_MCU_UART0 149U
#define TISCI_DEV_SPINLOCK0 150U
#define TISCI_DEV_TIMERMGR0 151U
#define TISCI_DEV_UART1 152U
#define TISCI_DEV_UART2 153U
#define TISCI_DEV_UART3 154U
#define TISCI_DEV_UART4 155U
#define TISCI_DEV_UART5 156U
#define TISCI_DEV_BOARD0 157U
#define TISCI_DEV_UART6 158U
#define TISCI_DEV_MCU_UART1 160U
#define TISCI_DEV_USB0 161U
#define TISCI_DEV_SERDES_10G0 162U
#define TISCI_DEV_PBIST0 163U
#define TISCI_DEV_PBIST1 164U
#define TISCI_DEV_PBIST2 165U
#define TISCI_DEV_PBIST3 166U
#define TISCI_DEV_COMPUTE_CLUSTER0_PBIST_0 167U
#define TISCI_DEV_ID_MAX 168U

#define TISCI_MSG_FLAG_RESERVED0 BIT(0)
/*
 * ACK-on-processed: request a response after handling, ACK on success and
 * NAK otherwise.
 */
#define TISCI_MSG_FLAG_AOP BIT(1)

/** Indicate that this message is marked secure */
#define TISCI_MSG_FLAG_SEC BIT(2)

/* Response success flag; missing one means NAK. */
#define TISCI_MSG_FLAG_ACK BIT(1)

/* TISCI Message IDs */
#define TISCI_MSG_VERSION (0x0002U)
#define TISCI_MSG_BOOT_NOTIFICATION (0x000AU)
#define TISCI_MSG_BOARD_CONFIG (0x000BU)
#define TISCI_MSG_BOARD_CONFIG_RM (0x000CU)
#define TISCI_MSG_BOARD_CONFIG_SECURITY (0x000DU)
#define TISCI_MSG_BOARD_CONFIG_PM (0x000EU)
#define TISCI_MSG_DM_VERSION (0x000FU)

#define TISCI_MSG_ENABLE_WDT (0x0000U)
#define TISCI_MSG_WAKE_RESET (0x0001U)
#define TISCI_MSG_WAKE_REASON (0x0003U)
#define TISCI_MSG_GOODBYE (0x0004U)
#define TISCI_MSG_SYS_RESET (0x0005U)

#define TISCI_MSG_QUERY_MSMC (0x0020U)
#define TISCI_MSG_GET_TRACE_CONFIG (0x0021U)
#define TISCI_MSG_QUERY_FW_CAPS (0x0022U)

#define TISCI_MSG_SET_CLOCK (0x0100U)
#define TISCI_MSG_GET_CLOCK (0x0101U)
#define TISCI_MSG_SET_CLOCK_PARENT (0x0102U)
#define TISCI_MSG_GET_CLOCK_PARENT (0x0103U)
#define TISCI_MSG_GET_NUM_CLOCK_PARENTS (0x0104U)
#define TISCI_MSG_SET_FREQ (0x010cU)
#define TISCI_MSG_QUERY_FREQ (0x010dU)
#define TISCI_MSG_GET_FREQ (0x010eU)

#define TISCI_MSG_SET_DEVICE (0x0200U)
#define TISCI_MSG_GET_DEVICE (0x0201U)

#define TISCI_MSG_SET_DEVICE_RESETS (0x0202U)
#define TISCI_MSG_DEVICE_DROP_POWERUP_REF (0x0203U)

#define TISCI_MSG_PREPARE_SLEEP (0x0300U)
#define TISCI_MSG_ENTER_SLEEP (0x0301U)
/* TI U-Boot 11.02.18 drivers/firmware/ti_sci.h (not in the TISCI pages) */
#define TISCI_MSG_CORE_RESUME (0x0304U)
#define TISCI_MSG_LPM_WAKE_REASON (0x0306U)
#define TISCI_MSG_SET_IO_ISOLATION (0x0307U)
#define TISCI_MSG_MIN_CONTEXT_RESTORE (0x0308U)
#define TISCI_MSG_LPM_GET_NEXT_SYS_MODE (0x030dU)
#define TISCI_MSG_LPM_ABORT (0x0311U)
#define TISCI_MSG_LPM_ENCRYPT (0x030fU)
#define TISCI_MSG_LPM_DECRYPT (0x0310U)
#define TISCI_MSG_GET_SUSPEND_INITIATOR (0x0312U)
#define TISCI_MSG_LPM_SAVE_ADDR (0x0313U)
/*
 * Low power modes, TISCI 11.02.15 pm/lpm.html "Supported low power modes":
 * the J784S4 has IO_ONLY_PLUS_DDR and SOC_OFF only.
 */
#define TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR 0x2U
#define TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF 0x5U
#define TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED 0xfeU
#define TISCI_MSG_VALUE_SLEEP_MODE_INVALID 0xffU
/* TI U-Boot 11.02.18 board/ti/j784s4/pm-cfg.yaml lpm_cfg suspend_initiator */
#define TISCI_J7_SUSPEND_INITIATOR_DEFAULT 0xaU

#define TISCI_MSG_RM_IRQ_SET (0x1000U)
#define TISCI_MSG_RM_IRQ_RELEASE (0x1001U)
#define TISCI_MSG_RM_RING_CFG (0x1110U)
#define TISCI_MSG_RM_GET_RESOURCE_RANGE (0x1500U)

#define TISCI_MSG_PROC_REQUEST (0xc000U)
#define TISCI_MSG_PROC_RELEASE (0xc001U)
#define TISCI_MSG_PROC_HANDOVER (0xc005U)
#define TISCI_MSG_SET_CONFIG (0xc100U)
#define TISCI_MSG_SET_CTRL (0xc101U)
#define TISCI_MSG_GET_STATUS (0xc400U)
#define TISCI_MSG_WAIT_PROC_BOOT_STATUS (0xc401U)
/* TI U-Boot drivers/firmware/ti_sci.h l.57, l.60; not handled */
#define TISCI_MSG_PROC_AUTH_BOOT_IMAGE (0xc120U)
#define TISCI_MSG_PROC_REPLAY_CERT (0xc402U)

#define TI_DMSC_DEV_TYPE_GP    0
#define TI_DMSC_DEV_TYPE_HS_FS 1
#define TI_DMSC_DEV_TYPE_HS_SE 2

/*
 * Security message IDs for K3 SA2UL, OTP and secure-boot TI-SCI services.
 * Layouts match the U-Boot/Zephyr TI-SCI protocol headers.
 */
#define TISCI_MSG_FWL_SET (0x9000U)
#define TISCI_MSG_FWL_GET (0x9001U)
#define TISCI_MSG_FWL_CHANGE_OWNER (0x9002U)
#define TISCI_MSG_INIT_FWL_DEVGRP (0x9046U)
/* TISCI 12.02 security/isc_ids: J784S4 only */
#define TISCI_MSG_CONFIGURE_ISC_IDS (0x9019U)
#define TISCI_MSG_ALLOW_FWL_CTRL_READ (0x902CU)
#define TISCI_MSG_FORBID_FWL_CTRL_READ (0x902DU)
#define TISCI_MSG_SA2UL_GET_DKEK (0x9029U)
#define TISCI_MSG_SEC_HANDOVER (0x9030U)
#define TISCI_MSG_SA2UL_SET_DKEK (0x9003U)
#define TISCI_MSG_SA2UL_RELEASE_DKEK (0x9004U)
#define TISCI_MSG_READ_SWREV (0x9033U)
#define TISCI_MSG_GET_SOC_UID (0x9021U)
#define TISCI_MSG_READ_KEYCNT_KEYREV (0x9034U)
/* Extended OTP and revisions (TISCI 12.02.03 security/extended_otp) */
#define TISCI_MSG_READ_OTP_MMR (0x9022U)
#define TISCI_MSG_WRITE_OTP_ROW (0x9023U)
#define TISCI_MSG_LOCK_OTP_ROW (0x9024U)
#define TISCI_MSG_SOFT_LOCK_OTP_WRITE_GLOBAL (0x9025U)
#define TISCI_MSG_GET_OTP_ROW_LOCK_STATUS (0x9026U)
#define TISCI_MSG_WRITE_SWREV (0x9032U)
#define TISCI_MSG_WRITE_KEYREV (0x9035U)

#define TISCI_MSG_MAX_ID (0xc500U)

/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 9 Processor 0) */
#define SCICLIENT_PROCID_A53_CL0_C0 (0x20U)
/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 9 Processor 1) */
#define SCICLIENT_PROCID_A53_CL0_C1 (0x21U)
/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 0 Processor 0) */
#define SCICLIENT_PROCID_R5_CL0_C0 (0x01U)
/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 0 Processor 1) */
#define SCICLIENT_PROCID_R5_CL0_C1 (0x02U)
/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 1 Processor 0) */
#define SCICLIENT_PROCID_R5_CL1_C0 (0x06U)
/** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 1 Processor 1) */
#define SCICLIENT_PROCID_R5_CL1_C1 (0x07U)
/*** AM64_MAIN_SEC_MMR_MAIN_0: (Cluster 16 Processor 0) */
#define SCICLIENT_PROCID_MCU_M4FSS0_C0 (0x18U)

#define TYPE_TI_DMSC "ti-dmsc"

OBJECT_DECLARE_SIMPLE_TYPE(TIDmscState, TI_DMSC)

/* Interrupt routers RM_IRQ_SET can reach. */
#define TI_DMSC_MAX_ROUTERS 8
/* Interrupt aggregators and ring accelerators RM messages can reach. */
#define TI_DMSC_MAX_NAVSS 2
/* INTAs: J784S4 main 321, MCU 331, MODSS 310 and 311 (links inta0..3) */
#define TI_DMSC_MAX_INTA 4
/* UDMAPs the RM_UDMAP_* and RM_PSIL_* messages reach (ti-dmsc-navss.c). */
#define TI_DMSC_MAX_UDMAPS 2
/* RM_PSIL_WRITE registers the stub keeps (ti-dmsc-navss.c). */
#define TI_DMSC_PSIL_REGS 64
/* RM_UDMAP_FLOW_DELEGATE delegations the DMSC keeps (ti-dmsc-navss.c). */
#define TI_DMSC_FLOW_DELEGATES 64

/* Default: 64 bytes -> 16 words */
#define TI_DMSC_MAX_WORDS 16
#define TI_DMSC_LPM_IRQ_MAX 1024
#define TI_DMSC_LPM_IRQ_WORDS 7     /* struct TisciMsgManageIrqReq */

/*
 * Requests a client may have queued on its receive thread: the depth of
 * the real secure proxy thread ("rx-thread-depths"; J784S4 thread 13,
 * A72_2's low priority write thread: 20 messages, TISCI sec_proxy.html).
 * TISCI's sec_proxy pages give every thread's depth (column "Number of
 * Messages", J784S4 12.02.03, read 2026-11-29); TI_DMSC_QUEUE_UNKNOWN (8,
 * chosen) is for a machine that has not taken it. No machine uses it
 * today: j784s4 gives each DMSC receive thread TI's depth (this queue;
 * the secure proxy's own read threads, the answers' side, take TI's
 * depths in ti-j784s4.c too). Without the property every thread gets
 * TI_DMSC_QUEUE_DEFAULT, the 16 credits the secure proxy reported before
 * there was a queue (the AM64x machine, unchanged to its guests).
 */
#define TI_DMSC_QUEUE_MAX 20
#define TI_DMSC_RX_SECURE BIT(0)
#define TI_DMSC_RX_QUIET  BIT(1)
#define TI_DMSC_RX_FORWARD BIT(2)
#define TI_DMSC_QUEUE_DEFAULT 16
#define TI_DMSC_QUEUE_UNKNOWN 8

/*
 * Minimal TISCI wire structs. Keep them packed and model only fields this
 * device actually consumes or returns.
 */
typedef struct TISciMsgHdr {
    uint16_t type;
    uint8_t host;
    uint8_t seq;
    uint32_t flags;
} QEMU_PACKED TISciMsgHdr;

struct TiSciMsgReqProcRequest {
    TISciMsgHdr hdr;
    uint8_t processor_id;
} QEMU_PACKED;

struct TiSciMsgReqProcRelease {
    TISciMsgHdr hdr;
    uint8_t processor_id;
} QEMU_PACKED;

/*
 * TISCI_MSG_PROC_HANDOVER request. Response is only TISciMsgHdr ACK/NAK.
 */
struct TiSciMsgReqProcHandover {
    TISciMsgHdr hdr;
    uint8_t processor_id;
    uint8_t host_id;
} QEMU_PACKED;

#define TISCI_MSG_VAL_PROC_BOOT_STATUS_FLAG_M4F_WFI (0x00000002U)

struct TisciMsgProcGetStatusReq {
    TISciMsgHdr hdr;
    uint8_t processor_id;
} QEMU_PACKED;

struct TisciMsgProcGetStatusResp {
    TISciMsgHdr hdr;
    uint8_t processor_id;
    uint32_t bootvector_lo;
    uint32_t bootvector_hi;
    uint32_t config_flags_1;
    uint32_t control_flags_1;
    uint32_t status_flags_1;
} QEMU_PACKED;

/*
 * WAIT_PROC_BOOT_STATUS request. Only processor_id is consumed by the no-op
 * handler, so the trailing wait/status fields are left out.
 */
struct TisciMsgReqWaitProcBootStatus {
    TISciMsgHdr hdr;
    uint8_t processor_id;
} QEMU_PACKED;

/*
 * SET_DEVICE matches the TISCI ABI layout: the reserved u32 before state is
 * on the wire and keeps the state byte aligned to SYSFW.
 */
struct TisciMsgSetDeviceReq {
    TISciMsgHdr hdr;
    uint32_t id;
    uint32_t reserved;
    uint8_t state;
} QEMU_PACKED;

struct TisciMsgSetDeviceResetsReq {
    TISciMsgHdr hdr;
    uint32_t id;
    uint32_t resets;
} QEMU_PACKED;

struct TiSciMsgQueryFwCapsResp {
    TISciMsgHdr hdr;
#define MSG_FLAG_CAPS_GENERIC BIT(0)
#define MSG_FLAG_CAPS_LPM_DEEP_SLEEP BIT(1)
#define MSG_FLAG_CAPS_LPM_MCU_ONLY BIT(2)
#define MSG_FLAG_CAPS_LPM_STANDBY BIT(3)
#define MSG_FLAG_CAPS_LPM_PARTIAL_IO BIT(4)
#define MSG_FLAG_CAPS_LPM_DM_MANAGED BIT(5)
#define MSG_FLAG_CAPS_LPM_IO_ONLY_PLUS_DDR BIT(6)
#define MSG_FLAG_CAPS_IO_ISOLATION BIT(7)
#define MSG_FLAG_CAPS_DM_SPLIT BIT(8)  /* core.html: "DM split mode" */
#define MSG_FLAG_CAPS_LPM_ABORT BIT(9)
#define MSG_FLAG_CAPS_LPM_ENCRYPT_IMAGE BIT(11)
#define MSG_FLAG_CAPS_LPM_BOARDCFG_MANAGED BIT(12)
#define MSG_FLAG_CAPS_LPM_IRQ_CONTEXT_LOST BIT(14)
#define MSG_FLAG_CAPS_LPM_CLOCK_CONTEXT_LOST BIT(15)
    uint64_t fw_caps;
} QEMU_PACKED;

/* TISCI 12.02.03 general/core.html, struct tisci_query_msmc_resp */
struct TiSciMsgQueryMsmcResp {
    TISciMsgHdr hdr;
    uint32_t msmc_start_low;
    uint32_t msmc_start_high;
    uint32_t msmc_end_low;
    uint32_t msmc_end_high;
} QEMU_PACKED;

struct TiSciMsgVersionResp {
    TISciMsgHdr hdr;
    char firmware_description[32];
    uint16_t firmware_revision;
    uint8_t abi_major;
    uint8_t abi_minor;
} QEMU_PACKED;

struct TisciMsgSetFreqReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint64_t min_freq_hz;
    uint64_t target_freq_hz;
    uint64_t max_freq_hz;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgQueryFreqReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint64_t min_freq_hz;
    uint64_t target_freq_hz;
    uint64_t max_freq_hz;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgQueryFreqResp {
    TISciMsgHdr hdr;
    uint64_t freq_hz;
} QEMU_PACKED;

/*
 * GET_FREQ has only device/clock in the request. The response is hdr plus
 * freq_hz, same payload as QUERY_FREQ.
 */
struct TisciMsgGetFreqReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgSetClockReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint8_t clk;
    uint8_t state;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgGetNumClockParentsReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgGetNumClockParentsResp {
    TISciMsgHdr hdr;
    uint8_t num_parents;
    uint32_t num_parents32;
} QEMU_PACKED;

struct TisciMsgGetClockParentReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgGetClockParentResp {
    TISciMsgHdr hdr;
    uint8_t parent;
    uint32_t parent32;
} QEMU_PACKED;

/*
 * TISCI_MSG_SET_CLOCK_PARENT request. Response is bare TISciMsgHdr ACK/NAK.
 */
struct TisciMsgSetClockParentReq {
    TISciMsgHdr hdr;
    uint32_t dev_id;
    uint8_t clk_id;
    uint8_t parent_id;
    uint32_t clk_id32;
    uint32_t parent_id32;
} QEMU_PACKED;

struct TisciMsgGetClockReq {
    TISciMsgHdr hdr;
    uint32_t device;
    uint8_t clk;
    uint32_t clk32;
} QEMU_PACKED;

struct TisciMsgGetClockResp {
    TISciMsgHdr hdr;
    uint8_t programmed_state;
    uint8_t current_state;
} QEMU_PACKED;

struct TisciMsgGetDeviceReq {
    TISciMsgHdr hdr;
    uint32_t id;
} QEMU_PACKED;

struct TisciMsgGetDeviceResp {
    TISciMsgHdr hdr;
    uint32_t context_loss_count;
    uint32_t resets;
    uint8_t programmed_state;
    uint8_t current_state;
} QEMU_PACKED;

/*
 * RM_GET_RESOURCE_RANGE request: type is the device id (bits 9:0 count),
 * subtype bits 5:0; secondary_host 0xff means the header's host.
 */
struct TisciMsgGetResourceRangeReq {
    TISciMsgHdr hdr;
    uint16_t type;
    uint8_t subtype;
    uint8_t secondary_host;
} QEMU_PACKED;

#define TISCI_MSG_RM_SECONDARY_HOST_INVALID 0xffU

struct TisciMsgGetResourceRangeResp {
    TISciMsgHdr hdr;
    uint16_t range_start;
    uint16_t range_num;
    uint16_t range_start_sec;
    uint16_t range_num_sec;
} QEMU_PACKED;

/* RM_IRQ_SET and RM_IRQ_RELEASE valid_params bits */
#define TISCI_MSG_RM_IRQ_DST_ID_VALID          (1U << 0)
#define TISCI_MSG_RM_IRQ_DST_HOST_IRQ_VALID    (1U << 1)
#define TISCI_MSG_RM_IRQ_IA_ID_VALID           (1U << 2)
#define TISCI_MSG_RM_IRQ_VINT_VALID            (1U << 3)
#define TISCI_MSG_RM_IRQ_GLOBAL_EVENT_VALID    (1U << 4)
#define TISCI_MSG_RM_IRQ_VINT_STATUS_BIT_VALID (1U << 5)
#define TISCI_MSG_RM_IRQ_SECONDARY_HOST_VALID  (1U << 31)

/* RM_IRQ_SET and RM_IRQ_RELEASE request. */
struct TisciMsgManageIrqReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t src_id;
    uint16_t src_index;
    uint16_t dst_id;
    uint16_t dst_host_irq;
    uint16_t ia_id;
    uint16_t vint;
    uint16_t global_event;
    uint8_t vint_status_bit;
    uint8_t secondary_host;
} QEMU_PACKED;

/* RM_RING_CFG request; valid_params bits are TI_K3_RING_CFG_*. */
struct TisciMsgRmRingCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t index;
    uint32_t addr_lo;
    uint32_t addr_hi;
    uint32_t count;
    uint8_t mode;
    uint8_t size;
    uint8_t order_id;
    uint16_t virtid;
    uint8_t asel;
} QEMU_PACKED;

/*
 * Security message layouts for K3 SA2UL, OTP and secure-boot services. They
 * match the U-Boot and Zephyr TI-SCI protocol headers.
 */
#define FWL_MAX_PRIVID_SLOTS 3U
#define TI_DMSC_FWL_WORDS 8U
/* "fwl-exception" GPIO inputs: one per firewall exception logger */
#define TI_DMSC_FWL_EXC_LINES 64

struct TisciMsgReqFwlSetFirewallRegion {
    TISciMsgHdr hdr;
    uint16_t fwl_id;
    uint16_t region;
    uint32_t n_permission_regs;
    uint32_t control;
    uint32_t permissions[FWL_MAX_PRIVID_SLOTS];
    uint64_t start_address;
    uint64_t end_address;
} QEMU_PACKED;

/* TISCI_MSG_FWL_SET response is bare generic ACK/NACK (TISciMsgHdr). */

struct TisciMsgReqFwlGetFirewallRegion {
    TISciMsgHdr hdr;
    uint16_t fwl_id;
    uint16_t region;
    uint32_t n_permission_regs;
} QEMU_PACKED;

struct TisciMsgRespFwlGetFirewallRegion {
    TISciMsgHdr hdr;
    uint16_t fwl_id;
    uint16_t region;
    uint32_t n_permission_regs;
    uint32_t control;
    uint32_t permissions[FWL_MAX_PRIVID_SLOTS];
    uint64_t start_address;
    uint64_t end_address;
} QEMU_PACKED;

struct TisciMsgReqFwlChangeOwnerInfo {
    TISciMsgHdr hdr;
    uint16_t fwl_id;
    uint16_t region;
    uint8_t owner_index;
} QEMU_PACKED;

struct TisciMsgRespFwlChangeOwnerInfo {
    TISciMsgHdr hdr;
    uint16_t fwl_id;
    uint16_t region;
    uint8_t owner_index;
    uint8_t owner_privid;
    uint16_t owner_permission_bits;
} QEMU_PACKED;

#define SA2UL_DKEK_KEY_LEN 32
#define KDF_LABEL_AND_CONTEXT_LEN_MAX 41

struct TisciMsgReqSa2ulGetDkek {
    TISciMsgHdr hdr;
    uint8_t sa2ul_instance;
    uint8_t kdf_label_len;
    uint8_t kdf_context_len;
    uint8_t kdf_label_and_context[KDF_LABEL_AND_CONTEXT_LEN_MAX];
} QEMU_PACKED;

struct TisciMsgRespSa2ulGetDkek {
    TISciMsgHdr hdr;
    uint8_t dkek[SA2UL_DKEK_KEY_LEN];
} QEMU_PACKED;

/* TI U-Boot 11.02.18 drivers/firmware/ti_sci.h, tisci_msg_lpm_save_ctx_addr */
struct TisciMsgReqLpmSaveAddr {
    TISciMsgHdr hdr;
    uint64_t ctx_addr;
    uint32_t size;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_prepare_sleep_req */
struct TisciMsgReqPrepareSleep {
    TISciMsgHdr hdr;
    uint8_t mode;
    uint32_t ctx_lo;
    uint32_t ctx_hi;
    uint32_t debug_flags;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_enter_sleep_req */
struct TisciMsgReqEnterSleep {
    TISciMsgHdr hdr;
    uint8_t mode;
    uint8_t proc_id;
    uint32_t core_resume_lo;
    uint32_t core_resume_hi;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_enter_sleep_resp */
struct TisciMsgRespEnterSleep {
    TISciMsgHdr hdr;
    uint32_t status;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_min_context_restore_req */
struct TisciMsgReqMinContextRestore {
    TISciMsgHdr hdr;
    uint32_t ctx_lo;
    uint32_t ctx_hi;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_enc_req_atf / tisci_msg_dec_req_atf */
struct TisciMsgReqLpmEncrypt {
    TISciMsgHdr hdr;
    uint64_t unencrypted_addr;
    uint32_t unencrypted_len;
} QEMU_PACKED;

/* TF-A v2.16 ti_sci_protocol.h, ti_sci_msg_resp_lpm_get_next_sys_mode */
struct TisciMsgRespGetNextSysMode {
    TISciMsgHdr hdr;
    uint8_t mode;
} QEMU_PACKED;

/* TISCI 11.02.15 pm/lpm.html, tisci_msg_get_suspend_initiator_resp */
struct TisciMsgRespGetSuspendInitiator {
    TISciMsgHdr hdr;
    uint32_t current_initiator;
} QEMU_PACKED;

struct TisciMsgRespReadSwrev {
    TISciMsgHdr hdr;
    uint32_t swrev;
} QEMU_PACKED;

struct TisciMsgRespReadKeycntKeyrev {
    TISciMsgHdr hdr;
    uint32_t keycnt;
    uint32_t keyrev;
} QEMU_PACKED;

typedef struct TIDmscClient TIDmscClient;

enum {
    TI_DMSC_OVR_ACK,      /* header-only ACK, the handler doesn't run */
    TI_DMSC_OVR_NAK,      /* header-only NAK, the handler doesn't run */
    TI_DMSC_OVR_DROP,     /* no answer, the handler doesn't run */
    TI_DMSC_OVR_DELAY,    /* the handler runs delay_us later */
};

typedef struct TIDmscOverride {
    uint16_t type;
    uint8_t action;
    uint32_t delay_us;
    uint64_t hits;
} TIDmscOverride;

typedef struct TIDmscDelayed TIDmscDelayed;

typedef void (*TiDmscMsgHandler)(TIDmscClient *client, TISciMsgHdr *hdr,
                                 uint16_t thread_id, const uint32_t *words,
                                 size_t nwords);

struct TIDmscClient {
    TIDmscState *dmsc;
    /*
     * The secure proxy this client's threads are on: "sec-proxy" (index 0
     * of "rx-thread-proxies") or "sec-proxy-mcu" (index 1).
     */
    TISecProxyState *sp;
    uint16_t rx_thread_id;
    uint16_t tx_thread_id;
    bool pending;               /* migration only, see pending_words */
    /*
     * Secure R5 clients add a 4-byte checksum/reserved word before the
     * normal TISciMsgHdr on requests and responses.
     */
    bool secure;
    /*
     * Secure framing, but no BOOT_NOTIFICATION at reset: TF-A and OP-TEE
     * on the A72 send the secure header word too, and would take a
     * notification for the answer to their first request.
     */
    bool no_boot_notification;
    /*
     * The DM's forward thread (DM2TIFS notify_resp, "rx-thread-flags"
     * TI_DMSC_RX_FORWARD): TI's PDK DM (sciclient_direct.c) has its own
     * RM program RM_IRQ_SET/RELEASE first and forwards them here only on
     * its ACK, so the source's OES and the INTA map may already be what
     * the request asks (ti_dmsc_rm_irq_event(), ti_dmsc_rm_irq_oes()).
     */
    bool forward;
    /*
     * The TISCI host that owns the client's threads ("rx-thread-hosts",
     * TISCI sec_proxy.html); 0: any. A request whose header names another
     * host is NAKed (TISCI_header: "The host field must contain a value
     * ... that corresponds to the host actually sending the message").
     */
    uint8_t host;
    /*
     * Requests committed and not yet handled, oldest first, at most
     * queue_depth (the thread's depth; the secure proxy's credits for the
     * thread are queue_depth - queue_count, so a sender that waits for a
     * credit never overflows it). The bottom half takes them in order.
     */
    uint32_t queue_depth;
    uint32_t queue_count;
    uint32_t queue_words[TI_DMSC_QUEUE_MAX][TI_DMSC_MAX_WORDS];
    uint32_t queue_nwords[TI_DMSC_QUEUE_MAX];
    /*
     * Migration only (vmstate version 1 fields): pending = a request is
     * queued, pending_words/nwords = the oldest one; the others travel in
     * the subsection "ti-dmsc/client/queue".
     */
    uint32_t pending_words[TI_DMSC_MAX_WORDS];
    uint32_t pending_nwords;

    /*
     * Set from the actual request's AOP bit before dispatch. The bottom
     * half handles one message at a time, so no extra locking is needed.
     */
    bool cur_req_wants_resp;
};

struct TIDmscState {
    DeviceState parent_obj;

    /* QOM link to SEC_PROXY */
    TISecProxyState *sec_proxy;
    /*
     * QOM link "sec-proxy-mcu": a second secure proxy (J784S4: the MCU
     * NAVSS's, where TI's R5 SPL talks to TIFS), for clients whose entry
     * in "rx-thread-proxies" is 1; unset: none.
     */
    TISecProxyState *sec_proxy_mcu;
    /*
     * QOM link "sec-proxy-boot" and "boot-notify-thread": where the secure
     * clients of "sec-proxy-mcu" get their BOOT_NOTIFICATION (J784S4: the
     * SA3 secure proxy's thread 5, TI U-Boot k3-j784s4-r5.dtsi l.65-68).
     * Unset: those clients get none.
     */
    TISecProxyState *sec_proxy_boot;
    uint16_t boot_notify_thread;
    /*
     * TISCI SYS_RESET (ti_dmsc_set_sys_reset(); NULL: a QEMU system reset):
     * the SoC's warm reset, so it can record its cause.
     */
    void (*sys_reset)(void *opaque);
    void *sys_reset_opaque;
    /*
     * The SoC's low-power entry (ti_dmsc_set_lpm_enter()): ENTER_SLEEP
     * hands the selected mode to it; NULL: ENTER_SLEEP is refused.
     */
    void (*lpm_enter)(void *opaque, uint8_t mode);
    void *lpm_enter_opaque;
    /*
     * QOM links "intr-router0".."intr-router3": the interrupt routers
     * RM_IRQ_SET programs, found by their TISCI device id; unset: NULL.
     */
    TIK3IntrState *intr[TI_DMSC_MAX_ROUTERS];
    /*
     * QOM links "inta<n>" and "ringacc<n>": the INTAs RM_IRQ_SET maps
     * events in and the ring accelerators RM_RING_CFG configures (and
     * RM_IRQ_SET takes as event sources), found by "tisci-dev-id".
     */
    TIK3IntaState *inta[TI_DMSC_MAX_INTA];
    TIK3RingaccState *ringacc[TI_DMSC_MAX_NAVSS];
    /* QOM links "udmap0", "udmap1", found by their TISCI device ids. */
    TIK3UdmapState *udmap[TI_DMSC_MAX_UDMAPS];
    /* QOM link "bcdma0": the J784S4's BCDMA CSI (TISCI 281), if any. */
    struct TIJ784S4BcdmaCsiState *bcdma;

    /* Config */
    uint16_t rx_thread_id; /* e.g. M4_0_WRITE_THREAD */
    uint16_t tx_thread_id; /* e.g. M4_0_READ_RESPONSE_THREAD */
    uint32_t num_rx_threads;
    uint16_t *rx_thread_ids;
    uint32_t num_tx_threads;
    uint16_t *tx_thread_ids;
    /* rx threads of clients, which use secure R5 transport framing */
    uint32_t num_secure_rx_threads;
    uint16_t *secure_rx_threads;
    /* rx threads of secure-framing clients that get no BOOT_NOTIFICATION */
    uint32_t num_quiet_secure_rx_threads;
    uint16_t *quiet_secure_rx_threads;
    /* "rx-thread-proxies": per rx thread 0 (sec-proxy) or 1 (-mcu) */
    uint32_t num_rx_thread_proxies;
    uint8_t *rx_thread_proxies;
    /* "mcu-secure-rx-threads": secure-framing clients on sec-proxy-mcu */
    uint32_t num_mcu_secure_rx_threads;
    uint16_t *mcu_secure_rx_threads;
    /*
     * "rx-thread-hosts": per rx thread its TISCI host (0: any);
     * "rx-thread-flags": per rx thread TI_DMSC_RX_SECURE (secure framing)
     * and TI_DMSC_RX_QUIET (no BOOT_NOTIFICATION); given, they replace
     * the secure-rx-threads lists for these clients.
     */
    uint32_t hfosc0_hz;     /* "hfosc0-hz": PLL reference; 0: the SoC's */
    uint32_t hfosc1_hz;     /* "hfosc1-hz": the board's HFOSC1; 0: none */
    /*
     * HFOSC0 has stopped toggling (the SoC's "hfosc0-stopped", a board
     * fault): the PLLs on it lose their reference; the MCU PLLs move to
     * the RC oscillator where the map's loss switch is enabled
     * (ti_dmsc_set_hfosc0_stopped()).
     */
    bool hfosc0_stopped;
    uint32_t num_rx_thread_hosts;
    uint8_t *rx_thread_hosts;
    uint32_t num_rx_thread_flags;
    uint8_t *rx_thread_flags;
    /* "rx-thread-depths": per rx thread its queue depth; empty: default */
    uint32_t num_rx_thread_depths;
    uint32_t *rx_thread_depths;
    uint64_t m4_cpu_id;       /* QEMU CPU index used for MCU M4 */
    char *soc;                /* "soc": SoC data, "am64x" or "j784s4" */
    const TIDmscSocData *soc_data; /* chosen at realize from "soc" */
    /*
     * Configurable behaviour. The VERSION reply:
     * "fw-revision" (0: the SoC's, J784S4 11 = 0x000b), "abi-major",
     * "abi-minor" (4.0), "fw-description" (NULL: the SoC's).
     */
    uint16_t fw_revision;
    uint8_t abi_major;
    uint8_t abi_minor;
    char *fw_description;
    /*
     * "tisci-override", writable at run time (QMP qom-set): per message
     * type an answer that replaces the handler's (ack, nak, drop) or
     * delays it (delay=US, QEMU_CLOCK_VIRTUAL). Delayed requests wait in
     * delayed; a reset drops them, migration doesn't carry them.
     */
    char *override_spec;
    TIDmscOverride *overrides;
    uint32_t num_overrides;
    QTAILQ_HEAD(, TIDmscDelayed) delayed;
    /*
     * RM rows (realize only): "rm-host-alias" DST=SRC gives host DST
     * copies of host SRC's rows, "rm-ranges" HOST:DEV:SUBTYPE:START:NUM
     * rows replace the table's rows of (DEV, SUBTYPE, HOST) (NUM 0: none).
     * rm is the table every RM lookup uses: the SoC's, or rm_merged.
     */
    char *rm_ranges_spec;
    char *rm_alias_spec;
    const TIDmscRmTable *rm;
    TIDmscRmTable rm_merged;
    uint64_t a53_cpu_id_base; /* MP affinity of A53 core 0 (core 1 = +1) */

    uint32_t msg_words; /* usually 16 */

    /* Optional async handling */
    QEMUBH *bh;
    /* Restarts the bottom half when the VM runs again (see ti_dmsc_bh()) */
    VMChangeStateEntry *vm_change;
    QemuMutex lock;

    TiDmscMsgHandler msg_handler[TISCI_MSG_MAX_ID];
    uint32_t num_clients;
    TIDmscClient *clients;

    /* Per device id below soc_data->dev_id_limit */
    uint8_t *dev_hw_state;   /* current: TISCI_MSG_VALUE_DEVICE_HW_STATE_* */
    uint8_t *dev_prog_state; /* programmed: TISCI_MSG_VALUE_DEVICE_SW_* */
    uint32_t *dev_resets;    /* SET_DEVICE_RESETS value (table SoCs) */
    /*
     * Each host's own SET_DEVICE state, dev_id * (num_hosts + 1) + host
     * index (the last slot: a host the SoC table doesn't list); the
     * device's programmed state is the highest of them (table SoCs).
     */
    uint8_t *dev_host_state;
    uint32_t vm_num_dev_hosts;
    uint8_t *dev_excl;       /* host + 1 holding MSG_FLAG_DEVICE_EXCLUSIVE */
    uint16_t *dev_flags;     /* the last SET_DEVICE's flags 8-10 */
    uint32_t *dev_ctx_loss;  /* GET_DEVICE context_loss_count */
    uint8_t *dev_was_on;     /* current state at the last PSC change */
    /*
     * The PSCs TISCI devices sit on (ti_dmsc_set_pscs(); NULL: none, the
     * AM64x): WKUP_PSC0, BOLTON_PSC0, PSC0 as TI U-Boot numbers them.
     */
    TIK3PscState *psc[3];
    const TIDmscPscDev *psc_devs;
    size_t num_psc_devs;
    const uint64_t *psc_pd_off;
    bool psc_busy;           /* the DMSC itself is driving a PSC */
    uint8_t *psc_driven;     /* per device: 1 driven, 2 a PSC missing */
    /*
     * Per LPSC (WKUP_PSC0, BOLTON_PSC0, PSC0): the module state held by
     * software outside TISCI (the boot flow's start state, the ROM, TI's
     * R5 SPL or SBL writing the PSC), 0 none (ti-dmsc.c "boot hold").
     * psc_synced: taken from the PSCs since the last reset.
     */
    uint8_t psc_hold[3][TI_K3_PSC_MAX_LPSC];
    bool psc_synced;
    /* Per entry of soc_data->clocks */
    uint64_t *clk_rate;
    uint16_t *clk_parent;    /* current parent clock id of a mux */
    uint8_t *clk_state;      /* TISCI_MSG_VALUE_CLOCK_SW_STATE_* */
    uint8_t *clk_allow;      /* 1: SET_CLOCK had ALLOW_FREQ_CHANGE */
    /* Clock outputs and CTRL_MMR selects (NULL: none, the AM64x) */
    const TIDmscClkMap *clk_map;
    Clock **clk_out;
    int *clk_out_idx;         /* clock table index of each output */
    uint32_t *clk_out_hz;     /* rate each output gives now (vmstate) */
    bool *clk_out_logged;     /* LOG_UNIMP given (not migrated) */
    bool *clksel_logged;
    /* Sets a select's register after a TISCI parent change (NULL: none) */
    void (*clksel_reflect)(void *opaque, unsigned int sel, uint32_t value,
                           uint32_t mask);
    void *clksel_reflect_opaque;
    /* The clock engine's registers (ti_dmsc_set_clk_regs(); NULL: none) */
    uint32_t (*clk_reg_read)(void *opaque, unsigned int dom,
                             unsigned int slot, hwaddr offset);
    void (*clk_reg_write)(void *opaque, unsigned int dom, hwaddr offset,
                          uint32_t value, uint32_t mask);
    void *clk_reg_opaque;
    /* Called when BOARD_CONFIG_PM is received (NULL: none) */
    void (*pm_bcfg_hook)(void *opaque);
    void *pm_bcfg_opaque;
    int *clk_link_idx;        /* clock table index of each engine link */
    uint32_t vm_num_clk_outs;
    /* Lengths of the arrays above, for the vmstate (SoC data, fixed). */
    uint32_t vm_num_devs;
    uint32_t vm_num_clocks;
    /*
     * Message types the model doesn't answer, or ACKs with zeros
     * (SA2UL_GET_DKEK, READ_SWREV, READ_KEYCNT_KEYREV): LOG_UNIMP once each
     */
    DECLARE_BITMAP(unimp_logged, 0x10000);
    bool m4_running;
    /*
     * The J7 low-power state (ti-dmsc.c, "The J7 family's low-power
     * messages"). LPM_SAVE_ADDR's context region; lpm_mode the board
     * config's lpm_mode (property "lpm-mode", or BOARD_CONFIG_PM's
     * lpm_cfg), lpm_next PREPARE_SLEEP's choice (NOT_SELECTED: none);
     * ENTER_SLEEP's processor and resume address; lpm_resuming: a
     * low-power exit is in progress (kept over the SoC's reset: TIFS
     * reads it from the MMRs, ti_dmsc_lpm_exit()), lpm_blob_len: the
     * LPM_ENCRYPT image held at the context region.
     */
    uint64_t lpm_ctx_addr;
    uint32_t lpm_ctx_size;
    bool lpm;
    uint8_t lpm_mode;
    uint8_t lpm_initiator;
    uint8_t lpm_next;
    uint8_t lpm_entered;
    uint8_t lpm_proc_id;
    uint64_t lpm_core_resume;
    bool lpm_resuming;
    uint32_t lpm_blob_len;
    bool lpm_last_nak;
    /*
     * The RM_IRQ_SET requests ACKed since the last low-power entry (the
     * IRQ context FW_CAPS bit 14 says is lost): released at the exit,
     * so TI's Linux re-sends them (ti_sci.c ti_sci_resume_noirq).
     */
    uint32_t lpm_irq_count;
    uint32_t lpm_irq_words[TI_DMSC_LPM_IRQ_MAX][TI_DMSC_LPM_IRQ_WORDS];
    /*
     * The board config's msmc_cache_size (BOARD_CONFIG, boardcfg_msmc),
     * the SoC's default until a board config carries one; QUERY_MSMC
     * answers from it.
     */
    uint8_t msmc_cache_size;
    /*
     * Firewall regions, TI_DMSC_FWL_WORDS words each, in soc_data->fwls
     * order (fwl_first[i] is firewall i's first region): CONTROL,
     * PERMISSION_0-2, START_ADDRESS_L/H, END_ADDRESS_L/H as the CBASS_FW
     * registers hold them (TRM 3.2.4.2.1), and fwl_owner the host index
     * CHANGE_OWNER gave (TI_DMSC_FWL_NO_OWNER: none yet).
     */
    uint32_t fwl_num_words;
    uint32_t *fwl_regs;
    uint32_t fwl_num_regions;
    uint8_t *fwl_owner;
    uint32_t *fwl_first;
    /*
     * Called (BQL held) after firewall i's regions changed (-1: all of
     * them), for the SoC's enforcement (hw/arm/ti-j784s4-fwl.c).
     */
    void (*fwl_notify)(void *opaque, int fwl);
    void *fwl_notify_opaque;
    /* ALLOW_FWL_CTRL_READ given (and not FORBID_FWL_CTRL_READ since) */
    bool fwl_ctrl_read;
    /* Firewall exception notifications seen (the _GLB loggers' lines) */
    uint32_t fwl_exceptions;
    /*
     * GET_TRACE_CONFIG's answer: the BOARD_CONFIG debug_cfg
     * trace_dst_enables, trace_src_enables (0 until a blob gives them).
     */
    /*
     * BOARD_CONFIG_SECURITY's processor access list (TISCI 3_boardcfg
     * BOARDCFG_SEC "Processor Access List", magic 0xF1EA, 32 entries):
     * processor_id (0: unused), proc_access_master, three
     * proc_access_secondary. All 0 (TI's sec-cfg.yaml, and until a blob
     * gives one): "no policing" (security/PROC_BOOT).
     */
    uint8_t proc_acl[32][5];
    uint16_t trace_dst_enables;
    uint16_t trace_src_enables;
    /*
     * RM_PSIL_WRITE's stored registers (ti-dmsc-navss.c, a stub): key
     * nav_id << 32 | thread << 16 | taddr, the value last written.
     */
    uint64_t psil_reg_key[TI_DMSC_PSIL_REGS];
    uint32_t psil_reg_val[TI_DMSC_PSIL_REGS];
    uint32_t psil_reg_count;
    /*
     * RM_UDMAP_FLOW_DELEGATE (ti-dmsc-navss.c): key dev_id << 16 |
     * flow_index, the delegated host; cleared at reset.
     */
    uint32_t flow_dlg_key[TI_DMSC_FLOW_DELEGATES];
    uint8_t flow_dlg_host[TI_DMSC_FLOW_DELEGATES];
    uint32_t flow_dlg_count;
    /*
     * Secure boot (ti-dmsc-auth.c): "device-type" 0 GP,
     * 1 HS-FS, 2 HS-SE (TI_DMSC_DEV_TYPE_*); on GP no handler is
     * registered and PROC_AUTH_BOOT gets the "no handler" NAK as before.
     * "smpkh": 128 hex digits, the OTP's SHA-512 of the customer key (HS-SE;
     * HS-FS ignores it); "smpkh-spki": it hashes the SubjectPublicKeyInfo,
     * not the RSAPublicKey; "swrev-sysfw": the OTP's minimum swrv.
     * "auth-strict" (default on): only TI's documented profile, RSA-4096,
     * PKCS#1 v1.5, SHA-512 (ti_k3_cert_check_strict()); off: whatever the
     * parser accepts.
     * "auth-memory-mcu": what clients of sec-proxy-mcu (TI's R5 SPL) see
     * (the MCU R5's view); others read the system memory, secure.
     */
    uint8_t device_type;
    char *smpkh_hex;
    bool smpkh_spki;
    uint32_t swrev_sysfw;
    bool auth_strict;
    bool smpkh_set;
    uint8_t smpkh[64];
    /*
     * The OTP (ti-dmsc-otp.c): the extended OTP's 32 MMRs as
     * loaded at power-on ("ext-otp", up to 256 hex digits, MMR 0 first,
     * each MMR 8 digits most significant first), its rows' locks, the
     * software revisions ("swrev-sbl", "swrev-brdcfg"; "swrev-sysfw"
     * above) and the key count and revision ("keycnt", "keyrev"; -1:
     * from device-type and smpkh).
     */
    char *ext_otp_hex;
    uint32_t otp_row[42];     /* the fuses, 25 bits a row */
    uint32_t otp_mmr[32];     /* their copy, loaded at power-on only */
    bool otp_warm_next;       /* ti_dmsc_next_reset_warm() */
    uint8_t otp_wlock[42];
    uint8_t otp_rlock[42];
    bool otp_soft_lock;
    /*
     * The security board configuration (ti-dmsc-otp.c): sec_bcfg_state 0
     * none (no security service), 1 TI's defaults standing in
     * ("sec-bcfg-standin": QEMU stands in for the boot chain that brings
     * it; a message replaces them), 2 in (later messages have no effect).
     * rom_sec_bcfg: the one TI's ROM hands over from tiboot3, taken at
     * every reset. From it: the extended OTP access table (host_id and
     * host_perms per MMR, write_host) and dkek_config; proc_acl above.
     */
    uint8_t sec_bcfg_state;
    bool sec_bcfg_standin;
    uint8_t *rom_sec_bcfg;
    size_t rom_sec_bcfg_len;
    uint8_t otp_host[32];
    uint8_t otp_perms[32];
    uint8_t otp_write_host;
    uint8_t dkek_hosts[4];
    uint8_t dkek_export;
    uint16_t dkek_owner;      /* SET_DKEK's host + 1; 0: free */
    /*
     * sec_handover_cfg's handover_msg_sender (ti-dmsc-otp.c): the one
     * host whose SEC_HANDOVER is accepted; 0 (TI's sec-cfg.yaml): none.
     */
    uint8_t sec_handover_sender;
    /*
     * The RM board configuration: rm_bcfg_in false = none yet, RM
     * requests are NAKed until BOARD_CONFIG_RM. "rm-bcfg-standin" (on):
     * in from reset, QEMU standing in for the boot chain that brings it
     * (the model's RM data is TI's rm-cfg.yaml built in).
     */
    bool rm_bcfg_in;
    bool rm_bcfg_standin;
    /*
     * "fwl-boot" (on): system firmware's boot configuration of the
     * firewalls and the RM's grants "at DMSC init" are applied over the
     * workbook's resets; off: the firewalls stay at the resets, the state
     * the boot ROM leaves before system firmware configures them.
     */
    bool fwl_boot;
    /*
     * More fuses, as hex digit strings: "bmpkh" (128: the backup key's
     * SHA-512), "smek" and "bmek" (64 each: the keys the HS-SE security
     * board configuration is encrypted with; test values, not secrets),
     * "kek" (64: the DKEK's root; unset: derived from the SoC UID),
     * "soc-uid" (64: GET_SOC_UID's answer; unset: zeros, or what
     * ti_dmsc_set_soc_uid() gave).
     */
    char *bmpkh_hex;
    char *smek_hex;
    char *bmek_hex;
    char *kek_hex;
    char *soc_uid_hex;
    bool bmpkh_set, smek_set, bmek_set, kek_set, soc_uid_set;
    uint8_t bmpkh[64];
    uint8_t smek[32];
    uint8_t bmek[32];
    uint8_t kek[32];
    uint8_t soc_uid[32];
    uint32_t swrev_sbl;
    uint32_t swrev_brdcfg;
    int32_t keycnt;
    int32_t keyrev;
    MemoryRegion *auth_mem_mcu;
    AddressSpace auth_as_mcu;
    /*
     * Application cores (ti-dmsc-proc.c), per entry of the SoC's core
     * table. Boot vectors from SET_CONFIG; entries 0-1 are the AM64x A53s'
     * of the series and keep their place in the vmstate.
     */
    const TIDmscCoreTable *core_table;
    uint64_t proc_bootvector[TI_DMSC_MAX_CORES];
    uint32_t proc_config[TI_DMSC_MAX_CORES];  /* SET_CONFIG config_flags_1 */
    uint32_t proc_ctrl[TI_DMSC_MAX_CORES];    /* SET_CTRL control_flags_1 */
    uint16_t proc_owner[TI_DMSC_MAX_CORES];   /* host id + 1; 0: free */
    uint32_t core_off_wait;   /* bit per core: put, waiting for WFI */
    uint32_t core_off_sent;   /* bit per core: the stop is queued */
    uint32_t core_on_wait;    /* bit per core: ON while still going off */
    /*
     * bit per core: arm_set_cpu_on() queued the start, which the vCPU
     * thread has not run yet (power_state still PSCI_OFF); cleared by
     * the work queued behind the start (core_start_ran()). A second ON
     * or a CORE_RESUME then queues another start behind it, at the boot
     * vector set by then (ti-dmsc-proc.c core_start()). The core's
     * LPSC counts it as on (ti_dmsc_core_lpsc_want()); a put stops the
     * core behind it. Not migrated: the vCPU work lists are not, and a
     * VM stop runs them first, so it is 0 whenever the state is saved.
     */
    uint32_t core_start_queued;
    uint32_t core_polls[TI_DMSC_MAX_CORES];
    QEMUTimer *core_timer;
    /*
     * WAIT_PROC_BOOT_STATUS in progress (ti-dmsc.c ti_dmsc_wait_pending()):
     * the request stays at the head of its queue while the firmware
     * polls. Not migrated: the wait starts again on the destination.
     */
    QEMUTimer *wait_timer;
    bool wait_active;
    int8_t wait_result;         /* -1: none; 0: timed out; 1: reached */
    uint8_t wait_iter_left;
    uint8_t wait_match;
    int64_t wait_next_ns;
    /* bit per core: AArch32 boot, a device state not modelled, logged */
    uint32_t core_aarch32_logged;
    uint32_t core_state_logged;
    /* (processor id, message) pairs logged as unimplemented */
    DECLARE_BITMAP(proc_unimp_logged, 256 * 8);
    /*
     * R5F processors without a CPU (ti-dmsc-proc.c), per entry of the
     * SoC's R5 table (J784S4 only). r5_mcu0_cpu ("mcu-r5f0-cpu"): MCU
     * R5FSS0 core 0 is a CPU of the machine, its entry is not used and
     * its messages are answered as before, without effect.
     */
    const TIDmscR5Table *r5_table;
    bool r5_mcu0_cpu;
    bool spl_clocks;         /* apply the clock map's spl[] at reset exit */
    uint64_t r5_bootvector[TI_DMSC_MAX_R5];
    uint32_t r5_config[TI_DMSC_MAX_R5];     /* SET_CONFIG config_flags_1 */
    uint32_t r5_ctrl[TI_DMSC_MAX_R5];       /* SET_CTRL control_flags_1 */
    uint16_t r5_owner[TI_DMSC_MAX_R5];      /* host id + 1; 0: free */
    uint32_t r5_logged;     /* bit per entry: "no R5 core runs" logged */
    /*
     * C7x processors (J784S4 C71SS0-3, ids 0x30-0x33; ti-dmsc-proc.c):
     * owner, boot vector and config flags, no core runs.
     */
    uint64_t c7x_bootvector[TI_DMSC_NUM_C7X];
    uint32_t c7x_config[TI_DMSC_NUM_C7X];   /* SET_CONFIG config_flags_1 */
    uint16_t c7x_owner[TI_DMSC_NUM_C7X];    /* host id + 1; 0: free */
    uint32_t c7x_logged;    /* bit per core: "no C7x code runs" logged */
    /*
     * bit per core: on as last told to its model, from its PSC0 LPSC
     * (ti_dmsc_c7x_psc_sync()); c7x_psc_defer while a SET_DEVICE drives
     * the PSC, which tells the model itself once done
     */
    uint8_t c7x_psc_on;
    bool c7x_psc_defer;
    /* SET_DEVICE of a C7x's device, told to its model (wiring, not state) */
    void (*c7x_hook[TI_DMSC_NUM_C7X])(void *opaque, bool on,
                                      uint64_t bootvector);
    void *c7x_hook_opaque[TI_DMSC_NUM_C7X];
    /* GET_STATUS status_flags_1 of a C7x from its model (wiring) */
    uint32_t (*c7x_status_hook[TI_DMSC_NUM_C7X])(void *opaque);
    /*
     * R5 entries that are CPUs: entries 0 to r5_cpus - 1 are
     * CPU index r5_cpu_first + entry ("r5-cpu-first", "r5-cpus"). Such a
     * core runs while its device is ON, its local reset deasserted and
     * CORE_HALT clear; r5_running: bit per entry, the DMSC started it.
     */
    uint32_t r5_cpu_first;
    uint32_t r5_cpus;
    uint32_t r5_running;
    /*
     * GPIO out "r5-tcm-init", one line per R5 entry: pulsed when the
     * core's device goes ON with MEM_INIT_DIS clear; the SoC zeroes the
     * core's ATCM and BTCM (the hardware's ECC auto-initialisation).
     */
    qemu_irq r5_tcm_init[TI_DMSC_MAX_R5];
    /*
     * Lockstep per cluster (ti-dmsc-proc.c), bit per cluster: the eFuse
     * ("r5-lockstep-en"), the programmed LOCKSTEP bit (SET_CONFIG of core
     * 0, CLSTR0_CFG bit 0) and the mode in effect, latched at the
     * cluster's power-up. GPIO out "r5-lockstep", one line per cluster:
     * the mode in effect (the SoC sizes core 0's TCMs). r5_clstr_cfg: the
     * other CLSTR0_CFG bits (TEINIT, DBG_NO_CLKSTOP, MEM_INIT_DIS), stored.
     * r5_secmmr: MAIN and MCU SEC_MMR, 0x45a40000-0x45a50fff (the
     * clusters' CLSTR0_CFG at 0x45a4n040 and 0x45a50040).
     * r5_rom_split: clusters the boot ROM starts split although their
     * eFuse permits lockstep (ti_dmsc_set_r5_rom_split()).
     */
    uint32_t r5_lockstep_en;
    uint32_t r5_rom_split;
    uint32_t r5_lockstep;
    uint32_t r5_lockstep_eff;
    uint32_t r5_clstr_cfg[4];
    qemu_irq r5_lockstep_out[4];
    MemoryRegion r5_secmmr;
    /*
     * SEC_MMR DBG_CTRL (0x45944000-0x45950fff): each core's DBG_CFG as
     * written (DBGEN 15:12, NIDEN 11:8; 0xA enables, reset 0xAA00).
     * r5_lpsc_off: bit per entry, SET_CTRL R5_LPSC = 0 holds the core's
     * LPSC off (MCU R5F only). r5_bootvec_hook: told each change of an
     * entry's boot vector (the SoC remaps the core's 32 bytes at 0).
     */
    uint32_t r5_dbg_cfg[TI_DMSC_MAX_R5];
    uint32_t r5_lpsc_off;
    MemoryRegion r5_secmmr_dbg;
    void (*r5_bootvec_hook)(void *opaque, int r5, uint64_t bootvector);
    void *r5_bootvec_opaque;
};

/*
 * A guest write of CTRL_MMR timer or RTI clock select @sel (an index into the
 * SoC's TIDmscClkMap sels) with the register's new @value: switches the
 * TISCI mux it is and updates the clock outputs.
 */
void ti_dmsc_clksel_write(TIDmscState *s, unsigned int sel, uint32_t value);

/*
 * The reverse: after a TISCI SET_CLOCK_PARENT of a select's mux, @fn gets
 * the select's index, the value of the new parent and the CLK_SEL mask, to
 * store in the register the way the firmware would. @fn must not call
 * ti_dmsc_clksel_write() (no loop).
 */
void ti_dmsc_set_clksel_reflect(TIDmscState *s,
                                void (*fn)(void *opaque, unsigned int sel,
                                           uint32_t value, uint32_t mask),
                                void *opaque);

/*
 * The clock engine's registers: @read gives register @offset of CTRL_MMR
 * or PLL block @dom (TI_DMSC_REG_*; @slot the PLL, 0 for a CTRL_MMR),
 * @write stores CTRL_MMR bits, or PLL bits (@offset: PLL * 4 KiB +
 * register), after a TISCI parent or rate change (it must not call
 * ti_dmsc_clk_regs_changed()).
 */
/*
 * The SoC gives the DMSC its PSCs and the TRM's device-to-LPSC table
 * (ti-dmsc-j784s4-psc.c): SET_DEVICE and SET_DEVICE_RESETS then drive
 * the LPSCs, GET_DEVICE and GET_CLOCK read them back.
 */
void ti_dmsc_set_pscs(TIDmscState *s, TIK3PscState *const psc[3],
                      const TIDmscPscDev *devs, size_t num_devs,
                      const uint64_t pd_off[3]);
/* The DMSC itself is moving a PSC (an "lpsc-on" edge is its own echo) */
bool ti_dmsc_psc_driving(TIDmscState *s);

/*
 * @fn runs when a PM board configuration (BOARD_CONFIG_PM) is received:
 * the SoC re-initialises the PLLs TI's firmware sets up at that point.
 */
void ti_dmsc_set_pm_bcfg_hook(TIDmscState *s, void (*fn)(void *opaque),
                              void *opaque);

void ti_dmsc_set_clk_regs(TIDmscState *s,
                          uint32_t (*read)(void *opaque, unsigned int dom,
                                           unsigned int slot, hwaddr offset),
                          void (*write)(void *opaque, unsigned int dom,
                                        hwaddr offset, uint32_t value,
                                        uint32_t mask),
                          void *opaque);

/* A PLL or engine CTRL_MMR register changed: re-evaluate the engine. */
void ti_dmsc_clk_regs_changed(TIDmscState *s);

/* The rate now of a PLL HSDIV output or SYSCLK0 (see ti-dmsc.c), and HFOSC0's */
struct TIDmscClkNode;
uint64_t ti_dmsc_clk_node_rate(TIDmscState *s, const struct TIDmscClkNode *n);
uint64_t ti_dmsc_hfosc0_rate(TIDmscState *s);
uint64_t ti_dmsc_hfosc1_rate(TIDmscState *s);
/*
 * HFOSC0 stops (@stopped) or toggles again; the caller re-evaluates the
 * engine (ti_dmsc_clk_regs_changed()).
 */
void ti_dmsc_set_hfosc0_stopped(TIDmscState *s, bool stopped);
/*
 * PLL @pll of domain @pll_dom (TI_DMSC_REG_MAIN_PLL / _MCU_PLL) has no
 * reference now: HFOSC0 stopped and the PLL's select is on it (no loss
 * switch to the RC oscillator).
 */
bool ti_dmsc_clk_pll_ref_stopped(TIDmscState *s, uint8_t pll_dom,
                                 uint8_t pll);

/* MAIN-domain reset (ti-dmsc.c): MAIN devices, clocks, A72 and MAIN R5. */
void ti_dmsc_main_reset(TIDmscState *s);
/*
 * The OTP and eFuses (ti-dmsc-otp.c). ti_dmsc_set_rom_sec_bcfg(): the
 * security board configuration (TISCI BOARDCFG_SEC structure) TI's ROM
 * hands the firmware from the boot image, taken at every reset.
 * ti_dmsc_next_reset_warm(): the next reset is a warm one, the extended
 * OTP MMRs keep their power-on
 * copy; ti_dmsc_next_reset_cold() undoes it (a power-on requested while
 * the warm reset was pending). ti_dmsc_set_soc_uid(): GET_SOC_UID's 32
 * bytes, before the first reset (the "soc-uid" property wins if the caller
 * checks soc_uid_set).
 */
void ti_dmsc_set_rom_sec_bcfg(TIDmscState *s, const uint8_t *blob, size_t len);
/*
 * ti_dmsc_active_pkh(): on HS-SE the OTP key hash a boot certificate's key
 * is checked against: the active key's, smpkh at key revision 1 (the
 * factory state), bmpkh at key revision 2 (after WRITE_KEYREV, or keyrev=2).
 * *fuse names it ("smpkh", "bmpkh"); NULL when that fuse is not set.
 */
const uint8_t *ti_dmsc_active_pkh(TIDmscState *s, const char **fuse);
/*
 * ti_dmsc_set_r5_rom_split(): the R5F clusters (bit n = cluster n, 0 the
 * MCU R5FSS0) the boot ROM starts in split mode at power-on whatever their
 * eFuse permits (TRM SPRUJ52E 4.3.3 Table 4-12 BOOTMODE[6], 4.5.4.1
 * Table 4-77 core_opts Split); taken at every reset (ti-dmsc-proc.c).
 */
void ti_dmsc_set_r5_rom_split(TIDmscState *s, uint32_t mask);
void ti_dmsc_next_reset_warm(TIDmscState *s);
void ti_dmsc_next_reset_cold(TIDmscState *s);
void ti_dmsc_set_soc_uid(TIDmscState *s, const uint8_t uid[32]);
bool ti_dmsc_dev_is_main(const TIDmscState *s, uint16_t id);
/*
 * 1: every LPSC of device @id is reset-isolated (MDCTL.RESETISO) in the
 * PSCs as they stand: a MAIN warm reset left it alone (ti-k3-psc.c)
 */
bool ti_dmsc_dev_reset_isolated(TIDmscState *s, uint16_t id);

/* @fn does TISCI SYS_RESET's reset instead of qemu_system_reset_request(). */
void ti_dmsc_set_sys_reset(TIDmscState *s, void (*fn)(void *opaque),
                           void *opaque);

/*
 * The J7 low-power modes. @fn is the SoC's entry into @mode (ENTER_SLEEP;
 * the SoC goes on to suspend the machine). ti_dmsc_lpm_select() is the
 * mode the next entry takes (PREPARE_SLEEP's, else the board config's).
 * ti_dmsc_lpm_exit(): the SoC is powered again after @mode; the IRQ
 * routes and the clock settings are lost (FW_CAPS bits 14, 15), the rest
 * of the firmware's context is restored from DDR. @cold: the SoC goes
 * through its power-on reset (the firmware boot path: TI's R5 SPL then
 * sends MIN_CONTEXT_RESTORE, LPM_DECRYPT, CORE_RESUME); else QEMU stands
 * in for that boot path and the firmware runs on at once.
 */
void ti_dmsc_set_lpm_enter(TIDmscState *s,
                           void (*fn)(void *opaque, uint8_t mode),
                           void *opaque);
uint8_t ti_dmsc_lpm_select(TIDmscState *s);
void ti_dmsc_lpm_entered(TIDmscState *s, uint8_t mode);
void ti_dmsc_lpm_exit(TIDmscState *s, bool cold);
/* CORE_RESUME done by QEMU (tispl=): ENTER_SLEEP's core at its address. */
void ti_dmsc_lpm_core_resume(TIDmscState *s);

/*
 * The firewall store, for the SoC's enforcement and its MMIO view of the
 * CBASS_FW registers: firewall index of fwl_id (-1 if none), and a
 * register read or write as TIFS's own (TRM 3.2.4 field access).
 */
int ti_dmsc_fwl_index(TIDmscState *s, uint16_t fwl_id);
uint32_t ti_dmsc_fwl_reg_read(TIDmscState *s, int fwl, uint32_t region,
                              unsigned word);
void ti_dmsc_fwl_reg_write(TIDmscState *s, int fwl, uint32_t region,
                           unsigned word, uint32_t val);
/* Firewalls with IDs @lo..@hi to the workbook's resets (a module reset). */
void ti_dmsc_fwl_module_reset(TIDmscState *s, uint16_t lo, uint16_t hi);
/*
 * The RM's grant of resource @index of unique type @type to the hosts the
 * RM board configuration assigns it (soc_data->fwl_rm_maps rows of that
 * type flagged TI_DMSC_FWL_RM_AT_CFG); for RM_PROXY_CFG.
 */
void ti_dmsc_fwl_rm_grant_at_cfg(TIDmscState *s, uint16_t type,
                                 uint32_t index);

#endif /* HW_MISC_TI_DMSC_H */
