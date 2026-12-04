/*
 * TI DMSC emulator (minimal TISCI service) as QOM device
 *
 * This is used together with a TI SEC_PROXY model. The SEC_PROXY stays the
 * transport/queue/data-window part, this device handles SYSFW/TISCI logic.
 *
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Per-SoC data
 * ------------
 * The "soc" property chooses the SoC data at realize (ti-dmsc-soc.h):
 *  - unset or "am64x": the AM64x answers of the series, unchanged on the
 *    wire: 168 device ids, each answered (an id it doesn't know reads
 *    ON/ON), the device state SET_DEVICE writes stored as both programmed
 *    and current state, every clock "2 parents, parent 0, 200 MHz", and the
 *    CPU side effects of devices 9, 135 and 136 and of the AM64x processor
 *    ids. Only the logging changed (see below).
 *  - "j784s4": TI's J784S4 device, host, processor and clock tables
 *    (ti-dmsc-j784s4.c has their sources, TISCI doc 12.02.03, fetched
 *    2026-11-27, and which values are inferred). Ids TI doesn't list NAK.
 *    Devices start off (programmed AUTO_OFF, current OFF), a choice: the
 *    model knows nothing of what ROM, SPL and U-Boot turned on. SET_DEVICE
 *    keeps each host's state apart (the device's is the highest) and
 *    honours MSG_FLAG_DEVICE_EXCLUSIVE; on the j784s4-evm the device's
 *    LPSCs follow (TRM Tables 5-11 to 5-13, ti-dmsc-j784s4-psc.c) and
 *    GET_DEVICE's current state and context_loss_count are read back from
 *    the PSCs ("TISCI devices and the PSCs" below). Without PSCs (the
 *    am64-virt with soc=j784s4) ON and RETENTION give current ON, AUTO_OFF
 *    current OFF. GET_CLOCK's current state follows the device.
 *    No CPU side effects: QEMU's PSCI owns the A72s, R5F and C7x cores
 *    don't exist. The eight R5F processors keep owner, boot vector,
 *    config and control flags (ti-dmsc-proc.c; MCU R5FSS0 core 0 not
 *    when it is a CPU, "mcu-r5f0-cpu"); the four C7x processors
 *    (0x30-0x33) keep owner, boot vector and config flags, GET_STATUS
 *    reads WFI (ti-dmsc-proc.c; no C7x code runs); the HSM processor
 *    messages are ACKed and do nothing.
 *    Clocks start at their table rate and default parent, requested state
 *    AUTO, current state READY. GET_FREQ gives the stored rate whatever the
 *    state of the clock or its device, as the real firmware does in
 *    practice (TI's doc says it NAKs a clock that is not enabled, but TI's
 *    Linux asks for clocks of devices still off and a real board logs no
 *    failure). SET_FREQ and QUERY_FREQ take the target rate if it is
 *    within the request's min and max (a fixed clock: its own rate); the
 *    real limits of each clock are not modelled. SET_CLOCK_PARENT takes
 *    the new parent's rate; a parent's rate change doesn't reach its muxes.
 *
 * Resource management, "j784s4" only (the AM64x NAKs all of it, logged as
 * unimplemented): RM_GET_RESOURCE_RANGE answers from the RM table of TI's
 * rm-cfg.yaml (ti-u-boot 11.02.18; ti-dmsc-j784s4-rm.c), for the header's
 * host or the secondary host; no row, or a device held back (DMA, rings,
 * proxies, INTAs), is a NAK. RM_IRQ_SET and RM_IRQ_RELEASE with
 * valid_params 0x3 (bit 31, secondary host, allowed) program the
 * interrupt router named by dst_id through the "intr-router<n>" links,
 * after the checks in ti_dmsc_handle_rm_irq(). With valid_params 0x3c
 * they map a ring's event in an INTA ("inta<n>", "ringacc<n>" links,
 * ti_dmsc_rm_irq_event()); other valid_params NAK. RM_RING_CFG
 * configures or resets a ring of a linked ring accelerator. Every RM
 * message finds its instance by TISCI id among the links (J784S4: the
 * main NAVSS's ring accelerator 315 and UDMAP 319 in slot 0, the MCU
 * NAVSS's 328 and 329 in slot 1, both rings' events into INTA 321).
 *
 * UDMA and PSI-L, "j784s4" only (ti-dmsc-navss.c): RM_UDMAP_TX_CH_CFG,
 * RM_UDMAP_RX_CH_CFG and RM_UDMAP_FLOW_CFG configure a linked UDMAP's
 * channel or flow (hw/dma/ti-k3-udmap.c) after the RM checks against the
 * host's rows; RM_PSIL_PAIR and RM_PSIL_UNPAIR pair a host's UDMA channel
 * with a registered PSI-L endpoint's thread (CPSW, the ADC's PDMA
 * threads); an endpoint that is not modelled is NAKed. RM_IRQ_SET with a
 * UDMAP as source maps a TR-mode channel's event in the INTA.
 *
 * Not modelled, for any SoC: board configuration contents, firewall
 * enforcement (FWL_* store the regions: ti_dmsc_handle_fwl_set()),
 * keys, low power modes, ownership between hosts.
 * Each message is traced (dmsc_request, dmsc_response); a message type
 * without a handler gets a header-only NAK and one LOG_UNIMP line per type.
 */

#include "qemu/osdep.h"
#include "qemu/crc32c.h"
#include "migration/vmstate.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev.h"
#include "hw/core/clock.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/resettable.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "system/address-spaces.h"
#include "target/arm/arm-powerctl.h"
#include "qemu/main-loop.h"
#include "hw/misc/ti-dmsc.h"
#include "hw/misc/ti-dmsc-navss.h"
#include "hw/misc/ti-j784s4-bcdma-csi.h"
#include "hw/misc/ti-dmsc-proc.h"
#include "trace.h"

/*
 * Responses, which go through sec-proxy, have one word less payload than the
 * slot size: word 0 is reserved by ti_sec_proxy_push_msg().
 * TI_DMSC_MAX_WORDS is the TISCI request limit, not transport capacity.
 */
#define TI_DMSC_SEC_PROXY_PAYLOAD_MAX \
    ((SEC_PROXY_MSG_MAX_WORDS - 1) * sizeof(uint32_t))

static const char *ti_dmsc_proc_name_from_id(uint32_t proc_id)
{
    switch (proc_id) {
    case SCICLIENT_PROCID_A53_CL0_C0:
        return "A53_CL0_C0";
    case SCICLIENT_PROCID_A53_CL0_C1:
        return "A53_CL0_C1";

    case SCICLIENT_PROCID_R5_CL0_C0:
        return "R5_CL0_C0";
    case SCICLIENT_PROCID_R5_CL0_C1:
        return "R5_CL0_C1";
    case SCICLIENT_PROCID_R5_CL1_C0:
        return "R5_CL1_C0";
    case SCICLIENT_PROCID_R5_CL1_C1:
        return "R5_CL1_C1";

    case SCICLIENT_PROCID_MCU_M4FSS0_C0:
        return "MCU_M4FSS0_C0";

    default:
        return "UNKNOWN_PROC";
    }
}

static const char *ti_dmsc_host_name_from_id(uint32_t host_id)
{
    switch (host_id) {
    case TISCI_HOST_ID_DMSC:
        return "DMSC";

    case TISCI_HOST_ID_MAIN_0_R5_0:
        return "MAIN_0_R5_0";
    case TISCI_HOST_ID_MAIN_0_R5_1:
        return "MAIN_0_R5_1";
    case TISCI_HOST_ID_MAIN_0_R5_2:
        return "MAIN_0_R5_2";
    case TISCI_HOST_ID_MAIN_0_R5_3:
        return "MAIN_0_R5_3";

    case TISCI_HOST_ID_A53_0:
        return "A53_0";
    case TISCI_HOST_ID_A53_1:
        return "A53_1";
    case TISCI_HOST_ID_A53_2:
        return "A53_2";
    case TISCI_HOST_ID_A53_3:
        return "A53_3";
    case TISCI_HOST_ID_A53_4:
        return "A53_4";

    case TISCI_HOST_ID_M4_0:
        return "M4_0";

    case TISCI_HOST_ID_MAIN_1_R5_0:
        return "MAIN_1_R5_0";
    case TISCI_HOST_ID_MAIN_1_R5_1:
        return "MAIN_1_R5_1";
    case TISCI_HOST_ID_MAIN_1_R5_2:
        return "MAIN_1_R5_2";
    case TISCI_HOST_ID_MAIN_1_R5_3:
        return "MAIN_1_R5_3";

    case TISCI_HOST_ID_ICSSG_0:
        return "ICSSG_0";
    case TISCI_HOST_ID_ICSSG_1:
        return "ICSSG_1";

    default:
        return "UNKNOWN_HOST";
    }
}

static const char *ti_dmsc_device_state_to_str(uint8_t state)
{
    switch (state) {
    case TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF:
        return "AUTO";
    case TISCI_MSG_VALUE_DEVICE_SW_STATE_RETENTION:
        return "RETENTION";
    case TISCI_MSG_VALUE_DEVICE_SW_STATE_ON:
        return "ON";
    default:
        return "UNKNOWN_STATE";
    }
}

static const char *ti_dmsc_device_name_from_id(uint32_t dev_id)
{
    switch (dev_id) {
    case TISCI_DEV_ADC0:
        return "ADC0";
    case TISCI_DEV_CMP_EVENT_INTROUTER0:
        return "CMP_EVENT_INTROUTER0";
    case TISCI_DEV_DBGSUSPENDROUTER0:
        return "DBGSUSPENDROUTER0";
    case TISCI_DEV_MAIN_GPIOMUX_INTROUTER0:
        return "MAIN_GPIOMUX_INTROUTER0";
    case TISCI_DEV_MCU_MCU_GPIOMUX_INTROUTER0:
        return "MCU_MCU_GPIOMUX_INTROUTER0";
    case TISCI_DEV_TIMESYNC_EVENT_INTROUTER0:
        return "TIMESYNC_EVENT_INTROUTER0";
    case TISCI_DEV_MCU_M4FSS0:
        return "MCU_M4FSS0";
    case TISCI_DEV_MCU_M4FSS0_CBASS_0:
        return "MCU_M4FSS0_CBASS_0";
    case TISCI_DEV_MCU_M4FSS0_CORE0:
        return "MCU_M4FSS0_CORE0";
    case TISCI_DEV_CPSW0:
        return "CPSW0";
    case TISCI_DEV_CPT2_AGGR0:
        return "CPT2_AGGR0";
    case TISCI_DEV_STM0:
        return "STM0";
    case TISCI_DEV_DCC0:
        return "DCC0";
    case TISCI_DEV_DCC1:
        return "DCC1";
    case TISCI_DEV_DCC2:
        return "DCC2";
    case TISCI_DEV_DCC3:
        return "DCC3";
    case TISCI_DEV_DCC4:
        return "DCC4";
    case TISCI_DEV_DCC5:
        return "DCC5";
    case TISCI_DEV_DMSC0:
        return "DMSC0";
    case TISCI_DEV_MCU_DCC0:
        return "MCU_DCC0";
    case TISCI_DEV_DEBUGSS_WRAP0:
        return "DEBUGSS_WRAP0";
    case TISCI_DEV_DMASS0:
        return "DMASS0";
    case TISCI_DEV_DMASS0_BCDMA_0:
        return "DMASS0_BCDMA_0";
    case TISCI_DEV_DMASS0_CBASS_0:
        return "DMASS0_CBASS_0";
    case TISCI_DEV_DMASS0_INTAGGR_0:
        return "DMASS0_INTAGGR_0";
    case TISCI_DEV_DMASS0_IPCSS_0:
        return "DMASS0_IPCSS_0";
    case TISCI_DEV_DMASS0_PKTDMA_0:
        return "DMASS0_PKTDMA_0";
    case TISCI_DEV_DMASS0_RINGACC_0:
        return "DMASS0_RINGACC_0";
    case TISCI_DEV_MCU_TIMER0:
        return "MCU_TIMER0";
    case TISCI_DEV_TIMER0:
        return "TIMER0";
    case TISCI_DEV_TIMER1:
        return "TIMER1";
    case TISCI_DEV_TIMER2:
        return "TIMER2";
    case TISCI_DEV_TIMER3:
        return "TIMER3";
    case TISCI_DEV_TIMER4:
        return "TIMER4";
    case TISCI_DEV_TIMER5:
        return "TIMER5";
    case TISCI_DEV_TIMER6:
        return "TIMER6";
    case TISCI_DEV_TIMER7:
        return "TIMER7";
    case TISCI_DEV_TIMER8:
        return "TIMER8";
    case TISCI_DEV_TIMER9:
        return "TIMER9";
    case TISCI_DEV_TIMER10:
        return "TIMER10";
    case TISCI_DEV_TIMER11:
        return "TIMER11";
    case TISCI_DEV_MCU_TIMER1:
        return "MCU_TIMER1";
    case TISCI_DEV_MCU_TIMER2:
        return "MCU_TIMER2";
    case TISCI_DEV_MCU_TIMER3:
        return "MCU_TIMER3";
    case TISCI_DEV_ECAP0:
        return "ECAP0";
    case TISCI_DEV_ECAP1:
        return "ECAP1";
    case TISCI_DEV_ECAP2:
        return "ECAP2";
    case TISCI_DEV_ELM0:
        return "ELM0";
    case TISCI_DEV_EMIF_DATA_0_VD:
        return "EMIF_DATA_0_VD";
    case TISCI_DEV_MMCSD0:
        return "MMCSD0";
    case TISCI_DEV_MMCSD1:
        return "MMCSD1";
    case TISCI_DEV_EQEP0:
        return "EQEP0";
    case TISCI_DEV_EQEP1:
        return "EQEP1";
    case TISCI_DEV_GTC0:
        return "GTC0";
    case TISCI_DEV_EQEP2:
        return "EQEP2";
    case TISCI_DEV_ESM0:
        return "ESM0";
    case TISCI_DEV_MCU_ESM0:
        return "MCU_ESM0";
    case TISCI_DEV_FSIRX0:
        return "FSIRX0";
    case TISCI_DEV_FSIRX1:
        return "FSIRX1";
    case TISCI_DEV_FSIRX2:
        return "FSIRX2";
    case TISCI_DEV_FSIRX3:
        return "FSIRX3";
    case TISCI_DEV_FSIRX4:
        return "FSIRX4";
    case TISCI_DEV_FSIRX5:
        return "FSIRX5";
    case TISCI_DEV_FSITX0:
        return "FSITX0";
    case TISCI_DEV_FSITX1:
        return "FSITX1";
    case TISCI_DEV_FSS0:
        return "FSS0";
    case TISCI_DEV_FSS0_FSAS_0:
        return "FSS0_FSAS_0";
    case TISCI_DEV_FSS0_OSPI_0:
        return "FSS0_OSPI_0";
    case TISCI_DEV_GICSS0:
        return "GICSS0";
    case TISCI_DEV_GPIO0:
        return "GPIO0";
    case TISCI_DEV_GPIO1:
        return "GPIO1";
    case TISCI_DEV_MCU_GPIO0:
        return "MCU_GPIO0";
    case TISCI_DEV_GPMC0:
        return "GPMC0";
    case TISCI_DEV_PRU_ICSSG0:
        return "PRU_ICSSG0";
    case TISCI_DEV_PRU_ICSSG1:
        return "PRU_ICSSG1";
    case TISCI_DEV_LED0:
        return "LED0";
    case TISCI_DEV_CPTS0:
        return "CPTS0";
    case TISCI_DEV_DDPA0:
        return "DDPA0";
    case TISCI_DEV_EPWM0:
        return "EPWM0";
    case TISCI_DEV_EPWM1:
        return "EPWM1";
    case TISCI_DEV_EPWM2:
        return "EPWM2";
    case TISCI_DEV_EPWM3:
        return "EPWM3";
    case TISCI_DEV_EPWM4:
        return "EPWM4";
    case TISCI_DEV_EPWM5:
        return "EPWM5";
    case TISCI_DEV_EPWM6:
        return "EPWM6";
    case TISCI_DEV_EPWM7:
        return "EPWM7";
    case TISCI_DEV_EPWM8:
        return "EPWM8";
    case TISCI_DEV_VTM0:
        return "VTM0";
    case TISCI_DEV_MAILBOX0:
        return "MAILBOX0";
    case TISCI_DEV_MAIN2MCU_VD:
        return "MAIN2MCU_VD";
    case TISCI_DEV_MCAN0:
        return "MCAN0";
    case TISCI_DEV_MCAN1:
        return "MCAN1";
    case TISCI_DEV_MCU_MCRC64_0:
        return "MCU_MCRC64_0";
    case TISCI_DEV_MCU2MAIN_VD:
        return "MCU2MAIN_VD";
    case TISCI_DEV_I2C0:
        return "I2C0";
    case TISCI_DEV_I2C1:
        return "I2C1";
    case TISCI_DEV_I2C2:
        return "I2C2";
    case TISCI_DEV_I2C3:
        return "I2C3";
    case TISCI_DEV_MCU_I2C0:
        return "MCU_I2C0";
    case TISCI_DEV_MCU_I2C1:
        return "MCU_I2C1";
    case TISCI_DEV_PCIE0:
        return "PCIE0";
    case TISCI_DEV_R5FSS0:
        return "R5FSS0";
    case TISCI_DEV_R5FSS1:
        return "R5FSS1";
    case TISCI_DEV_R5FSS0_CORE0:
        return "R5FSS0_CORE0";
    case TISCI_DEV_R5FSS0_CORE1:
        return "R5FSS0_CORE1";
    case TISCI_DEV_R5FSS1_CORE0:
        return "R5FSS1_CORE0";
    case TISCI_DEV_R5FSS1_CORE1:
        return "R5FSS1_CORE1";
    case TISCI_DEV_RTI0:
        return "RTI0";
    case TISCI_DEV_RTI1:
        return "RTI1";
    case TISCI_DEV_RTI8:
        return "RTI8";
    case TISCI_DEV_RTI9:
        return "RTI9";
    case TISCI_DEV_RTI10:
        return "RTI10";
    case TISCI_DEV_RTI11:
        return "RTI11";
    case TISCI_DEV_MCU_RTI0:
        return "MCU_RTI0";
    case TISCI_DEV_SA2_UL0:
        return "SA2_UL0";
    case TISCI_DEV_COMPUTE_CLUSTER0:
        return "COMPUTE_CLUSTER0";
    case TISCI_DEV_A53SS0_CORE_0:
        return "A53SS0_CORE_0";
    case TISCI_DEV_A53SS0_CORE_1:
        return "A53SS0_CORE_1";
    case TISCI_DEV_A53SS0:
        return "A53SS0";
    case TISCI_DEV_DDR16SS0:
        return "DDR16SS0";
    case TISCI_DEV_PSC0:
        return "PSC0";
    case TISCI_DEV_MCU_PSC0:
        return "MCU_PSC0";
    case TISCI_DEV_MCSPI0:
        return "MCSPI0";
    case TISCI_DEV_MCSPI1:
        return "MCSPI1";
    case TISCI_DEV_MCSPI2:
        return "MCSPI2";
    case TISCI_DEV_MCSPI3:
        return "MCSPI3";
    case TISCI_DEV_MCSPI4:
        return "MCSPI4";
    case TISCI_DEV_UART0:
        return "UART0";
    case TISCI_DEV_MCU_MCSPI0:
        return "MCU_MCSPI0";
    case TISCI_DEV_MCU_MCSPI1:
        return "MCU_MCSPI1";
    case TISCI_DEV_MCU_UART0:
        return "MCU_UART0";
    case TISCI_DEV_SPINLOCK0:
        return "SPINLOCK0";
    case TISCI_DEV_TIMERMGR0:
        return "TIMERMGR0";
    case TISCI_DEV_UART1:
        return "UART1";
    case TISCI_DEV_UART2:
        return "UART2";
    case TISCI_DEV_UART3:
        return "UART3";
    case TISCI_DEV_UART4:
        return "UART4";
    case TISCI_DEV_UART5:
        return "UART5";
    case TISCI_DEV_BOARD0:
        return "BOARD0";
    case TISCI_DEV_UART6:
        return "UART6";
    case TISCI_DEV_MCU_UART1:
        return "MCU_UART1";
    case TISCI_DEV_USB0:
        return "USB0";
    case TISCI_DEV_SERDES_10G0:
        return "SERDES_10G0";
    case TISCI_DEV_PBIST0:
        return "PBIST0";
    case TISCI_DEV_PBIST1:
        return "PBIST1";
    case TISCI_DEV_PBIST2:
        return "PBIST2";
    case TISCI_DEV_PBIST3:
        return "PBIST3";
    case TISCI_DEV_COMPUTE_CLUSTER0_PBIST_0:
        return "COMPUTE_CLUSTER0_PBIST_0";
    default:
        return "UNKNOWN";
    }
}

/* Names for traces, from the SoC's tables or the AM64x lists above. */
static const char *ti_dmsc_host_name(TIDmscState *s, uint32_t host)
{
    const TIDmscHost *h;

    if (!s->soc_data->hosts) {
        return ti_dmsc_host_name_from_id(host);
    }
    h = ti_dmsc_soc_host(s->soc_data, host);
    return h ? h->name : "UNKNOWN_HOST";
}

static const char *ti_dmsc_dev_name(TIDmscState *s, uint32_t id)
{
    const TIDmscDevice *d;

    if (!s->soc_data->devices) {
        return ti_dmsc_device_name_from_id(id);
    }
    d = ti_dmsc_soc_device(s->soc_data, id);
    return d ? d->name : "UNKNOWN";
}

static const char *ti_dmsc_proc_name(TIDmscState *s, uint32_t id)
{
    const TIDmscProc *p;

    if (!s->soc_data->procs) {
        return ti_dmsc_proc_name_from_id(id);
    }
    p = ti_dmsc_soc_proc(s->soc_data, id);
    return p ? p->name : "UNKNOWN_PROC";
}

/* Clock id from the 8-bit field, or the 32-bit one if that says 255. */
static uint32_t ti_dmsc_clk_id(uint8_t clk, uint32_t clk32)
{
    return clk == TISCI_MSG_CLK_ID_EXT ? clk32 : clk;
}

/* Index of (dev, clk) in the SoC's clock table, or -1 (traced). */
static int ti_dmsc_clock_find(TIDmscState *s, const char *op, uint32_t dev,
                              uint32_t clk)
{
    int idx = ti_dmsc_soc_clock_index(s->soc_data, dev, clk);

    if (idx < 0) {
        trace_dmsc_clock_nak(op, dev, ti_dmsc_dev_name(s, dev), clk);
    }
    return idx;
}

/*
 * Clock outputs to the timer and RTI models. An output gives its TISCI
 * clock's rate, unless that comes from a source the model has no rate for
 * (0 Hz, an external pin, a generic placeholder rate): then it keeps the
 * rate it had and logs once.
 */
static bool ti_dmsc_clk_out_rate(TIDmscState *s, int idx, uint64_t *hz)
{
    const TIDmscClock *c = &s->soc_data->clocks[idx];

    *hz = s->clk_rate[idx];
    if (c->flags & TI_DMSC_CLK_MUX) {
        int p = ti_dmsc_soc_clock_index(s->soc_data, c->dev,
                                        s->clk_parent[idx]);

        if (p < 0 ||
            s->soc_data->clocks[p].rate_src == TI_DMSC_RATE_GENERIC ||
            s->soc_data->clocks[p].rate_src == TI_DMSC_RATE_EXTERNAL) {
            return false;
        }
    }
    return *hz > 0 && *hz <= UINT32_MAX;
}

static void ti_dmsc_clk_outs_update(TIDmscState *s, bool force)
{
    for (uint32_t i = 0; i < s->vm_num_clk_outs; i++) {
        const TIDmscClkOut *o = &s->clk_map->outs[i];
        int idx = s->clk_out_idx[i];
        uint64_t hz;

        if (!ti_dmsc_clk_out_rate(s, idx, &hz)) {
            if (!s->clk_out_logged[i]) {
                s->clk_out_logged[i] = true;
                qemu_log_mask(LOG_UNIMP, "ti-dmsc: clock %u/%u (%s) now "
                              "%" PRIu64 " Hz from parent %u, a source not "
                              "modelled; its device keeps counting at %u Hz "
                              "(logged once)\n", o->dev, o->clk,
                              ti_dmsc_dev_name(s, o->dev), hz,
                              s->clk_parent[idx], s->clk_out_hz[i]);
            }
            if (!force || s->clk_out_hz[i]) {
                continue;
            }
            hz = s->soc_data->clocks[idx].rate_hz;
        }
        if (force || hz != s->clk_out_hz[i]) {
            s->clk_out_hz[i] = hz;
            clock_update_hz(s->clk_out[i], hz);
        }
    }
}

/* Select @n's rate to the clock and mux following it. */
static void ti_dmsc_clksel_propagate(TIDmscState *s, unsigned int n)
{
    const TIDmscClkSel *e = &s->clk_map->sels[n];
    int sel, f, m;

    if (!e->follow_dev) {
        return;
    }
    sel = ti_dmsc_soc_clock_index(s->soc_data, e->sel_dev, e->sel_clk);
    f = ti_dmsc_soc_clock_index(s->soc_data, e->follow_dev, e->follow_clk);
    m = ti_dmsc_soc_clock_index(s->soc_data, e->follow_dev, e->follow_mux);
    s->clk_rate[f] = s->clk_rate[sel];
    if (s->clk_parent[m] == e->follow_clk) {
        s->clk_rate[m] = s->clk_rate[f];
    }
}

/* After a TISCI change of clock @idx's parent or rate. */
static void ti_dmsc_clk_changed(TIDmscState *s, int idx)
{
    if (!s->clk_map) {
        return;
    }
    for (unsigned int n = 0; n < s->clk_map->num_sels; n++) {
        const TIDmscClkSel *e = &s->clk_map->sels[n];

        if (ti_dmsc_soc_clock_index(s->soc_data, e->sel_dev,
                                    e->sel_clk) == idx) {
            ti_dmsc_clksel_propagate(s, n);
        }
    }
    ti_dmsc_clk_outs_update(s, false);
}

void ti_dmsc_set_clksel_reflect(TIDmscState *s,
                                void (*fn)(void *opaque, unsigned int sel,
                                           uint32_t value, uint32_t mask),
                                void *opaque)
{
    s->clksel_reflect = fn;
    s->clksel_reflect_opaque = opaque;
}

/*
 * After SET_CLOCK_PARENT of mux @idx: each CTRL_MMR select that is this
 * mux gets the select value of the new parent, as the firmware writes it.
 */
static void ti_dmsc_clksel_reflect(TIDmscState *s, int idx)
{
    if (!s->clk_map || !s->clksel_reflect) {
        return;
    }
    for (unsigned int n = 0; n < s->clk_map->num_sels; n++) {
        const TIDmscClkSel *e = &s->clk_map->sels[n];

        if (e->rate_dev ||
            ti_dmsc_soc_clock_index(s->soc_data, e->sel_dev,
                                    e->sel_clk) != idx) {
            continue;
        }
        for (unsigned int v = 0; v < e->num_vals; v++) {
            if (e->map[v] == s->clk_parent[idx]) {
                s->clksel_reflect(s->clksel_reflect_opaque, n, v,
                                  e->sel_mask);
                break;
            }
        }
    }
}

void ti_dmsc_clksel_write(TIDmscState *s, unsigned int n, uint32_t value)
{
    const TIDmscClkSel *e;
    uint32_t v;
    int sel, src;

    if (!s->clk_map || n >= s->clk_map->num_sels) {
        return;
    }
    e = &s->clk_map->sels[n];
    v = value & e->sel_mask;
    sel = ti_dmsc_soc_clock_index(s->soc_data, e->sel_dev, e->sel_clk);
    src = v < e->num_vals ?
        ti_dmsc_soc_clock_index(s->soc_data,
                                e->rate_dev ? e->rate_dev : e->sel_dev,
                                e->map[v]) : -1;
    if ((value & e->unimp_mask) || src < 0) {
        if (!s->clksel_logged[n]) {
            s->clksel_logged[n] = true;
            qemu_log_mask(LOG_UNIMP, "ti-dmsc: clock select %u "
                          "(clock %u/%u) value 0x%x not modelled (AFS "
                          "source or no such parent); the rate stays "
                          "(logged once)\n", n, e->sel_dev, e->sel_clk,
                          value);
        }
        return;
    }
    if (!e->rate_dev) {
        s->clk_parent[sel] = e->map[v];
    }
    s->clk_rate[sel] = s->clk_rate[src];
    trace_dmsc_clock_rate("CTRL_MMR CLKSEL", e->sel_dev, e->sel_clk,
                          s->clk_rate[sel]);
    ti_dmsc_clksel_propagate(s, n);
    ti_dmsc_clk_outs_update(s, false);
}

/*
 * The clock engine (see TIDmscClkLink): rates and mux parents computed from
 * the PLL and CTRL_MMR registers the SoC lets the model read.
 */
#define TI_DMSC_PLL_FREQ_CTRL0  0x30
#define TI_DMSC_PLL_FREQ_CTRL1  0x34
#define TI_DMSC_PLL_DIV_CTRL    0x38
#define TI_DMSC_PLL_HSDIV_CTRL0 0x80
#define TI_DMSC_PLL_CTRL        0x20
#define TI_DMSC_PLL_STAT        0x24    /* bit 0: LOCK */
#define TI_DMSC_PLL_CTRL_BYPASS_EN    (1u << 31)
#define TI_DMSC_PLL_CTRL_BYP_LOCKLOSS (1u << 16)
#define TI_DMSC_PLL_CTRL_PLL_EN       (1u << 15)
#define TI_DMSC_PLL_CTRL_INTL_BYP_EN  (1u << 8)
#define TI_DMSC_PLL_CTRL_POSTDIV_EN   (1u << 4)
#define TI_DMSC_PLL_CTRL_DSM_EN       (1u << 1)
#define TI_DMSC_PLL_HSDIV_RESET       (1u << 31)
#define TI_DMSC_PLL_HSDIV_CLKOUT_EN   (1u << 15)

void ti_dmsc_set_pm_bcfg_hook(TIDmscState *s, void (*fn)(void *opaque),
                              void *opaque)
{
    s->pm_bcfg_hook = fn;
    s->pm_bcfg_opaque = opaque;
}

void ti_dmsc_set_clk_regs(TIDmscState *s,
                          uint32_t (*read)(void *opaque, unsigned int dom,
                                           unsigned int slot, hwaddr offset),
                          void (*write)(void *opaque, unsigned int dom,
                                        hwaddr offset, uint32_t value,
                                        uint32_t mask),
                          void *opaque)
{
    s->clk_reg_read = read;
    s->clk_reg_write = write;
    s->clk_reg_opaque = opaque;
}

/*
 * A PLL output (TI's TISCI pll_data page and U-Boot clk-k3-pll.c, FRACF
 * 16FFT): VCO = ref * (M + FRAC / 2^24) / REF_DIV; CLKOUT = VCO /
 * (POST_DIV1 * POST_DIV2); HSDIV0-4 = VCO / (div + 1), HSDIV5-9 = CLKOUT /
 * (div + 1). Bypass (TRM SPRUJ52E 5.4.8.4.1.2.2-3, Figure 5-19, the "GF
 * Bypass Mux" PLL_EXTBYPASS): CTRL BYPASS_EN, or BYP_ON_LOCKLOSS with the
 * PLL not locked (STAT.LOCK 0: PLL_EN clear, the reference stopped, or a
 * lock window of ti-k3-pll, which tells the engine when it ends), puts FREF on
 * every HSDIVj_CLKOUT (U-Boot clk-k3-pll.c ti_pll_clk_get_rate() l.298:
 * "in bypass" the parent's rate). Otherwise a PLL with PLL_EN clear gives
 * nothing, and an HSDIV gives nothing while CLKOUT_EN (bit 15) is clear
 * or RESET (bit 31) is set (Figure 5-19: ENABLE, RESET of the divider).
 * CTRL (workbook sheets 219/220): DSM_EN clear is "integer divide mode",
 * so FRAC does not count; CLK_POSTDIV_EN clear holds FOUTPOSTDIV low, so
 * HSDIV5 and up give nothing; INTL_BYP_EN set derives the output clocks
 * from FREF (the internal bypass mux of Figure 5-18, in front of the post
 * dividers).
 */
static uint64_t ti_dmsc_clk_node_div_hz(TIDmscState *s,
                                        const TIDmscClkNode *n,
                                        uint32_t div);

static uint64_t ti_dmsc_clk_node_hz(TIDmscState *s, const TIDmscClkNode *n)
{
    return ti_dmsc_clk_node_div_hz(s, n, 0);
}

/* The reference select register of PLL @pll of domain @pll_dom. */
static uint32_t ti_dmsc_clk_pll_sel(TIDmscState *s, uint8_t pll_dom,
                                    uint8_t pll)
{
    const TIDmscClkMap *m = s->clk_map;

    return s->clk_reg_read(s->clk_reg_opaque, m->ref_dom, 0,
                           pll_dom == TI_DMSC_REG_MCU_PLL ? m->mcu_ref_reg :
                           m->main_ref_reg + 4 * pll);
}

/*
 * MAIN PLL @pll of domain @pll_dom has its second reference mux
 * (TIDmscClkMap xref_shift) set: it runs on the board clock that mux
 * selects (TRM SPRUJ52E Table 5-43: MAIN_PLL4_CLKSEL[4] XREF_SEL 1,
 * EXT_REFCLK1), whatever CLK_SEL says.
 */
static bool ti_dmsc_clk_pll_xref(TIDmscState *s, uint8_t pll_dom,
                                 uint8_t pll)
{
    const TIDmscClkMap *m = s->clk_map;

    return m->ref_dom && m->xref_shift && pll_dom != TI_DMSC_REG_MCU_PLL &&
           pll == m->xref_pll &&
           ((ti_dmsc_clk_pll_sel(s, pll_dom, pll) >> m->xref_shift) & 1);
}

/*
 * PLL @pll of domain @pll_dom takes HFOSC0 (true), or its select's other
 * source (false); *@stopped: HFOSC0 is that reference and has stopped.
 */
static bool ti_dmsc_clk_pll_on_hfosc0(TIDmscState *s, uint8_t pll_dom,
                                      uint8_t pll, bool *stopped)
{
    const TIDmscClkMap *m = s->clk_map;
    bool mcu = pll_dom == TI_DMSC_REG_MCU_PLL;
    bool sel1 = false;

    if (ti_dmsc_clk_pll_xref(s, pll_dom, pll)) {
        *stopped = false;
        return false;
    }
    if (m->ref_dom) {
        sel1 = (ti_dmsc_clk_pll_sel(s, pll_dom, pll) >>
                (mcu ? m->mcu_ref_shift : 0)) & 1;
    }
    if (mcu && m->mcu_ref_loss_switch) {
        /*
         * TRM SPRUJ52E 5.4.7.2, Figure 5-14, Table 5-41 and sheet 76
         * MCU_PLL_CLKSEL[8] CLKLOSS_SWTCH_EN: when set, MCU PLL[2:0]
         * move to CLK_12M_RC by themselves once HFOSC0 is seen lost;
         * HFOSC0 as long as it runs.
         */
        sel1 = sel1 && s->hfosc0_stopped;
    }
    *stopped = !sel1 && s->hfosc0_stopped;
    return !sel1;
}

bool ti_dmsc_clk_pll_ref_stopped(TIDmscState *s, uint8_t pll_dom,
                                 uint8_t pll)
{
    bool stopped = false;

    if (s->clk_map && s->clk_reg_read) {
        ti_dmsc_clk_pll_on_hfosc0(s, pll_dom, pll, &stopped);
    }
    return stopped;
}

void ti_dmsc_set_hfosc0_stopped(TIDmscState *s, bool stopped)
{
    s->hfosc0_stopped = stopped;
}

/* The reference of PLL @pll of domain @pll_dom (TIDmscClkMap ref_dom). */
static uint64_t ti_dmsc_clk_pll_ref(TIDmscState *s, uint8_t pll_dom,
                                    uint8_t pll)
{
    const TIDmscClkMap *m = s->clk_map;
    bool stopped;

    if (ti_dmsc_clk_pll_on_hfosc0(s, pll_dom, pll, &stopped)) {
        /* "hfosc0-hz": the board's crystal (J784S4: the boot pins) */
        return stopped ? 0 : s->hfosc0_hz ? s->hfosc0_hz : m->pll_ref_hz;
    }
    if (ti_dmsc_clk_pll_xref(s, pll_dom, pll)) {
        /* HW-VERIFY(clk): MAIN_PLL4_CLKSEL[4] XREF_SEL = 1 makes MAIN PLL4 (AUDIO0) run on EXT_REFCLK1 at the rate the firmware was told by SET_FREQ of BOARD0 157/99 (EXT_REFCLK1_OUT; 0 Hz, the PLL's outputs stopped, until then), whatever CLK_SEL (bit 0) says, and the switch is instant (no lock window); TI: TRM SPRUJ52E 5.4.8.3.2 Table 5-43 and sheet 76 MAIN_PLL4_CLKSEL "1'b1 - Use EXT_REFCLK1", Table 5-36 EXT_REFCLK1 up to 100 MHz; neither says whether the PLL relocks or what the PMMC reports for a pin clock it was not told of; check: feed EXT_REFCLK1 (pin from the EVM's clock generator, e.g. 24.576 MHz), SET_FREQ 157/99 to it, set bit 4 of WKUP_CTRL_MMR0 0x43008090 and read GET_FREQ (0x010e) dev 265 clk 1 (MCASP0 AUX parent MAIN PLL4 HSDIV0; k3conf dump clock 265): the rate scaled by 24.576 / 19.2 means the model is right */
        int idx = ti_dmsc_soc_clock_index(s->soc_data, m->xref_dev,
                                          m->xref_clk);

        return idx < 0 ? 0 : s->clk_rate[idx];
    }
    if (pll_dom == TI_DMSC_REG_MCU_PLL) {
        return m->mcu_ref1_hz;
    }
    /* MAIN select 1: HFOSC1 where the map names its control register */
    return m->main_ref1_hz ? m->main_ref1_hz : ti_dmsc_hfosc1_rate(s);
}

/*
 * The PLL is held in bypass by its select register's warm-reset bypass
 * (TIDmscClkMap warm_byp_bits; TRM SPRUJ52E 5.3.8: BYPASS_SW_OVRD = 1
 * with BYP_WARM_RST = 1 keeps a warm-reset-bypassed PLL in bypass until
 * software clears BYP_WARM_RST).
 */
static bool ti_dmsc_clk_pll_warm_byp(TIDmscState *s, uint8_t pll_dom,
                                     uint8_t pll)
{
    const TIDmscClkMap *m = s->clk_map;

    if (!m->ref_dom || !m->warm_byp_bits ||
        (pll_dom != TI_DMSC_REG_MCU_PLL &&
         (pll >= 32 || !(m->warm_byp_main & (1u << pll))))) {
        return false;
    }
    return (ti_dmsc_clk_pll_sel(s, pll_dom, pll) & m->warm_byp_bits) ==
           m->warm_byp_bits;
}

/* The node's rate with HSDIV divider @div (1-128; 0: the register's). */
static uint64_t ti_dmsc_clk_node_div_hz(TIDmscState *s,
                                        const TIDmscClkNode *n,
                                        uint32_t div)
{
    void *o = s->clk_reg_opaque;
    uint64_t m, vco;
    uint32_t dc, ref, pd, ctrl;

    if (n->fixed_hz) {
        return n->fixed_hz;
    }
    if (n->ctrl_dom) {
        /* a PLL controller: SYSCLKOUT / PLLDIVn (divider 1-32) */
        uint32_t cd = s->clk_reg_read(o, n->ctrl_dom, 0,
                                      TI_DMSC_PLLCTRL_DIV(n->ctrl_div));
        uint64_t in;

        if (!s->clk_reg_read(o, n->ctrl_dom, 0, TI_DMSC_PLLCTRL_SYSCLKOUT)) {
            in = ti_dmsc_clk_pll_ref(s, n->pll_dom, 0);
        } else {
            TIDmscClkNode pn = { 0, n->pll_dom, n->pll, n->hsdiv };

            in = ti_dmsc_clk_node_div_hz(s, &pn, div);
        }
        return cd ? in / cd : 0;
    }
    m = ((uint64_t)(s->clk_reg_read(o, n->pll_dom, n->pll,
                                    TI_DMSC_PLL_FREQ_CTRL0) & 0xfff) << 24) |
        (s->clk_reg_read(o, n->pll_dom, n->pll, TI_DMSC_PLL_FREQ_CTRL1) &
         0xffffff);
    dc = s->clk_reg_read(o, n->pll_dom, n->pll, TI_DMSC_PLL_DIV_CTRL);
    ref = dc & 0x3f;
    pd = ((dc >> 16) & 7) * ((dc >> 24) & 7);
    if (!ref || !pd) {
        return 0;
    }
    ctrl = s->clk_reg_read(o, n->pll_dom, n->pll, TI_DMSC_PLL_CTRL);
    if ((ctrl & TI_DMSC_PLL_CTRL_BYPASS_EN) ||
        ((ctrl & TI_DMSC_PLL_CTRL_BYP_LOCKLOSS) &&
         !(s->clk_reg_read(o, n->pll_dom, n->pll, TI_DMSC_PLL_STAT) & 1)) ||
        ti_dmsc_clk_pll_warm_byp(s, n->pll_dom, n->pll)) {
        /* HW-VERIFY(clk): with CTRL.BYPASS_EN set (or BYP_ON_LOCKLOSS set and the PLL not enabled) every HSDIV output of the PLL carries FREF undivided, whatever its HSDIV_CTRL divider, CLKOUT_EN and RESET say; TI: TRM SPRUJ52E Table 5-45 "HSDIV_CLKOUT = FREF before lock or during relock" and Figure 5-19 (the glitch-free bypass mux drawn after the divider): the implementer's reading of the figure; check: put an unused PLL with an OBSCLK-selectable HSDIV output in bypass (unlock KICK0/KICK1 at +0x10/+0x14, set CTRL bit 31 at +0x20) and measure that output on the OBSCLK0 pin with a scope or a DCC: FREF (19.2 MHz on the EVM) means the model is right, FREF / (HSDIV + 1) means the divider stays in the path; no register shows it */
        return ti_dmsc_clk_pll_ref(s, n->pll_dom, n->pll);
    }
    if (ctrl & TI_DMSC_PLL_CTRL_INTL_BYP_EN) {
        /* HW-VERIFY(clk): with CTRL.INTL_BYP_EN (bit 8) set a PLL's outputs run at FREF divided as the VCO would be (HSDIV0-4: FREF / (HSDIV + 1), HSDIV5-9: FREF / (POST_DIV1 x POST_DIV2) / (HSDIV + 1)), whatever PLL_EN says; TI: workbook sheets 219/220 CTRL INTL_BYP_EN "Output clocks are derived from the FREF reference clock" (an asynchronous mux that can glitch), TRM SPRUJ52E Figure 5-18 draws the BYPASS mux between the VCO and the post dividers; neither says whether the HSDIVs divide FREF or whether PLL_EN matters; check: on MAIN PLL14 (0x0068E000, unlocked with 0x68EF3490 / 0xD172BC5A at +0x10/+0x14, no running clock on it), HSDIV_CTRL0 0x8003, MAIN_DCC4 (0x00810000) counting CLKSRC1 5 (PLL14 HSDIVOUT0 / 4, TRM Table 5-35) against CLK_12M_RC: set CTRL bit 8 (0x0068E020) and read the count: 1.2 MHz (19.2 / 4 / 4) means the model is right, 4.8 MHz that the HSDIV is bypassed too */
        vco = ti_dmsc_clk_pll_ref(s, n->pll_dom, n->pll);
    } else {
        if (!(ctrl & TI_DMSC_PLL_CTRL_PLL_EN)) {
            return 0;
        }
        if (!(ctrl & TI_DMSC_PLL_CTRL_DSM_EN)) {
            m &= ~0xffffffull;  /* integer divide mode: FRAC unused */
        }
        vco = ((ti_dmsc_clk_pll_ref(s, n->pll_dom, n->pll) * m) / ref) >> 24;
    }
    if (n->hsdiv == TI_DMSC_HSDIV_VCO) {
        return vco;
    }
    if (n->hsdiv >= 5 && !(ctrl & TI_DMSC_PLL_CTRL_POSTDIV_EN)) {
        return 0;   /* FOUTPOSTDIV held low */
    }
    if (!div) {
        uint32_t h = s->clk_reg_read(o, n->pll_dom, n->pll,
                                     TI_DMSC_PLL_HSDIV_CTRL0 + 4 * n->hsdiv);

        if (!(h & TI_DMSC_PLL_HSDIV_CLKOUT_EN) ||
            (h & TI_DMSC_PLL_HSDIV_RESET)) {
            return 0;
        }
        div = (h & 0x7f) + 1;
    }
    return (n->hsdiv < 5 ? vco : vco / pd) / div;
}

/*
 * The rate now of a clock source the clock engine knows by its registers:
 * a PLL's HSDIV output, or (ctrl_dom) a PLL controller's SYSCLKOUT /
 * PLLDIVn; a fixed node gives its rate. 0 without a clock engine.
 */
uint64_t ti_dmsc_clk_node_rate(TIDmscState *s, const TIDmscClkNode *n)
{
    if (!s->clk_map || !s->clk_reg_read) {
        return n->fixed_hz;
    }
    return ti_dmsc_clk_node_hz(s, n);
}

/* The PLLs' reference (HFOSC0): the board's crystal, or the SoC's default */
uint64_t ti_dmsc_hfosc0_rate(TIDmscState *s)
{
    if (s->hfosc0_stopped) {
        return 0;
    }
    return s->hfosc0_hz ? s->hfosc0_hz : s->clk_map ? s->clk_map->pll_ref_hz
                                                      : 0;
}

/*
 * HFOSC1 (TRM SPRUJ52E 5.4.7.1.1: "By default, HFOSC1 is disabled"): the
 * board's crystal or clock on OSC1_XI ("hfosc1-hz", 0 when the board has
 * none) while WKUP_CTRL_MMR0 HFOSC1_CTRL PD_C (bit 7, reset 1) is 0, or
 * with BP_C (bit 4) set: the clock driven on XI passes in bypass (sheet
 * 76: with PD_C set "Oscillator output is tristated if bp_c=0").
 */
/* HW-VERIFY(clk): HFOSC1_CLK runs at the board's rate as soon as HFOSC1_CTRL PD_C is cleared (no start-up time) and, with PD_C still set, whenever BP_C is set (a clock on OSC1_XI passed through); TI: sheet 76 HFOSC1_CTRL PD_C "When set, oscillator is disabled. Oscillator output is tristated if bp_c=0", BP_C "When set oscillator is in bypass mode", 5.4.7.1.1 gives no start-up time; check: on a board with an HFOSC1 crystal, MAIN PLL7 moved to it (WKUP_CTRL_MMR0 0x430080A0 = 1, partition 2 unlocked), count a MAIN PLL7 output on a DCC with HFOSC1_CTRL 0x43008014 = 0x80, 0x00 and 0x90 */
uint64_t ti_dmsc_hfosc1_rate(TIDmscState *s)
{
    const TIDmscClkMap *m = s->clk_map;
    uint32_t ctrl;

    if (!s->hfosc1_hz || !m || !m->hfosc1_ctrl || !s->clk_reg_read) {
        return 0;
    }
    ctrl = s->clk_reg_read(s->clk_reg_opaque, TI_DMSC_REG_WKUP_MMR, 0,
                           m->hfosc1_ctrl);
    return (!(ctrl & (1u << 7)) || (ctrl & (1u << 4))) ? s->hfosc1_hz : 0;
}

static uint32_t ti_dmsc_clk_link_field(TIDmscState *s,
                                       const TIDmscClkLink *l)
{
    return (s->clk_reg_read(s->clk_reg_opaque, l->reg_dom, 0, l->reg) >>
            l->shift) & ((1u << l->width) - 1);
}

/* A RATE or DIV link's rate with divider field @field. */
static uint64_t ti_dmsc_clk_link_hz(TIDmscState *s, const TIDmscClkLink *l,
                                    uint32_t field)
{
    uint64_t hz = ti_dmsc_clk_node_hz(s, &s->clk_map->nodes[l->node]);

    hz /= l->postdiv ? l->postdiv : 1;
    return l->kind == TI_DMSC_LINK_DIV ? hz / (field + 1) : hz;
}

static bool ti_dmsc_clk_engine_on(TIDmscState *s)
{
    return s->clk_map && s->clk_map->num_links && s->clk_reg_read;
}

static int ti_dmsc_clk_engine_link(TIDmscState *s, int idx);

/*
 * A mux of the device that is no engine link and selects engine clock
 * @idx now runs at its rate @hz (a mux's parents are the same device's
 * clocks, next to it in the sorted table).
 */
static void ti_dmsc_clk_engine_follow(TIDmscState *s, int idx, uint64_t hz)
{
    const TIDmscSocData *soc = s->soc_data;
    const TIDmscClock *c = &soc->clocks[idx];

    for (int j = idx - 1; j >= 0 && soc->clocks[j].dev == c->dev; j--) {
        if ((soc->clocks[j].flags & TI_DMSC_CLK_MUX) &&
            s->clk_parent[j] == c->clk && s->clk_rate[j] != hz &&
            ti_dmsc_clk_engine_link(s, j) < 0) {
            s->clk_rate[j] = hz;
            trace_dmsc_clock_rate("ENGINE", c->dev, soc->clocks[j].clk, hz);
        }
    }
}

static void ti_dmsc_clk_engine_eval(TIDmscState *s)
{
    if (!ti_dmsc_clk_engine_on(s)) {
        return;
    }
    for (size_t i = 0; i < s->clk_map->num_links; i++) {
        const TIDmscClkLink *l = &s->clk_map->links[i];
        int idx = s->clk_link_idx[i];
        uint64_t hz;

        if (idx < 0) {
            continue;
        }
        if (l->kind == TI_DMSC_LINK_MUX) {
            uint32_t parent = l->base + ti_dmsc_clk_link_field(s, l);
            int pidx = ti_dmsc_soc_clock_index(s->soc_data, l->dev, parent);

            if (pidx < 0 ||
                !ti_dmsc_soc_clock_has_parent(s->soc_data, idx, parent)) {
                /* A reserved select value: the mux stays as it was. */
                continue;
            }
            s->clk_parent[idx] = parent;
            hz = s->clk_rate[pidx];
        } else {
            hz = ti_dmsc_clk_link_hz(s, l, l->kind == TI_DMSC_LINK_DIV ?
                                     ti_dmsc_clk_link_field(s, l) : 0);
        }
        if (hz != s->clk_rate[idx]) {
            s->clk_rate[idx] = hz;
            trace_dmsc_clock_rate("ENGINE", l->dev, l->clk, hz);
        }
        if (l->kind != TI_DMSC_LINK_MUX) {
            ti_dmsc_clk_engine_follow(s, idx, hz);
        }
    }
    ti_dmsc_clk_outs_update(s, false);
}

void ti_dmsc_clk_regs_changed(TIDmscState *s)
{
    ti_dmsc_clk_engine_eval(s);
}

/* The engine link that is clock @idx, or -1. */
static int ti_dmsc_clk_engine_link(TIDmscState *s, int idx)
{
    if (!ti_dmsc_clk_engine_on(s)) {
        return -1;
    }
    for (size_t i = 0; i < s->clk_map->num_links; i++) {
        if (s->clk_link_idx[i] == idx) {
            return i;
        }
    }
    return -1;
}

/* After SET_CLOCK_PARENT of an engine mux: its select field, as TI's DM. */
static bool ti_dmsc_clk_engine_parent(TIDmscState *s, int idx)
{
    int li = ti_dmsc_clk_engine_link(s, idx);
    const TIDmscClkLink *l;

    if (li < 0 || s->clk_map->links[li].kind != TI_DMSC_LINK_MUX) {
        return false;
    }
    l = &s->clk_map->links[li];
    if (s->clk_reg_write) {
        s->clk_reg_write(s->clk_reg_opaque, l->reg_dom, l->reg,
                         (uint32_t)(s->clk_parent[idx] - l->base) << l->shift,
                         ((1u << l->width) - 1) << l->shift);
    }
    ti_dmsc_clk_engine_eval(s);
    return true;
}

/*
 * The RATE link clock @idx takes its rate from now, when that is a PLL
 * HSDIV output a SET_FREQ may program: the clock's own link, or for a mux
 * (an engine link or not) its selected parent's (TI's PM code, TF-A v2.16
 * drivers/ti/pd/ti_device_clk.c ti_dev_clk_set_freq(): "If the clock is a
 * mux type, the request is sent to the parent to avoid switching the mux").
 * A PLL controller output, a fixed source and a VCO output are none. -1.
 */
static int ti_dmsc_clk_hsdiv_source(TIDmscState *s, int idx)
{
    const TIDmscSocData *soc = s->soc_data;
    const TIDmscClock *c = &soc->clocks[idx];
    const TIDmscClkLink *l;
    const TIDmscClkNode *n;
    int li;

    if (c->flags & TI_DMSC_CLK_MUX) {
        int p = ti_dmsc_soc_clock_index(soc, c->dev, s->clk_parent[idx]);

        if (p < 0) {
            return -1;
        }
        idx = p;
    }
    li = ti_dmsc_clk_engine_link(s, idx);
    if (li < 0) {
        return -1;
    }
    l = &s->clk_map->links[li];
    n = &s->clk_map->nodes[l->node];
    if (l->kind != TI_DMSC_LINK_RATE || n->fixed_hz || n->ctrl_dom ||
        n->hsdiv == TI_DMSC_HSDIV_VCO) {
        return -1;
    }
    return li;
}

/*
 * The clock that runs on clock @ci: itself, or for a mux's parent option
 * the mux while it selects it (-1 while it does not).
 */
static int ti_dmsc_clk_user(TIDmscState *s, int ci)
{
    const TIDmscSocData *soc = s->soc_data;
    const TIDmscClock *c = &soc->clocks[ci];

    if (!(c->flags & TI_DMSC_CLK_PARENT)) {
        return ci;
    }
    for (int j = ci - 1; j >= 0 && soc->clocks[j].dev == c->dev; j--) {
        if ((soc->clocks[j].flags & TI_DMSC_CLK_MUX) &&
            ti_dmsc_soc_clock_has_parent(soc, j, c->clk)) {
            return s->clk_parent[j] == c->clk ? j : -1;
        }
    }
    return ci;
}

static uint8_t ti_dmsc_dev_current(TIDmscState *s, uint16_t id);

/*
 * TISCI pm/clocks.html: a clock is enabled while it is REQuested, or in
 * AUTO with its device on ("If the device is enabled, then the clock is
 * enabled"). "Enabled" is the device as the firmware has it, i.e. set ON
 * through TISCI (its programmed state), not its LPSC: an LPSC that is on
 * without a TISCI request (a direct boot's start state, which TI's R5 SPL
 * reaches with direct PSC writes, or a sibling's) does not enable the
 * device's clocks.
 */
/* HW-VERIFY(clk): a clock in AUTO counts as enabled (so SET_FREQ without ALLOW_FREQ_CHANGE changes nothing) only while its device is set ON through TISCI, not while its LPSC is merely on; TI: pm/clocks "If the device is enabled, then the clock is enabled", silent on an LPSC turned on by direct PSC writes; check: after TI's R5 SPL (which writes GTC0's LPSC 9 itself), from the A72 send SET_FREQ GTC0 (61) clk 0 to 250 MHz without the flag and read MAIN_PLL0 HSDIV_CTRL6 0x00680098: changed means the firmware does not count the LPSC */
static bool ti_dmsc_clk_enabled(TIDmscState *s, int idx)
{
    uint8_t st = s->clk_state[idx];

    return st == TISCI_MSG_VALUE_CLOCK_SW_STATE_REQ ||
           (st == TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO &&
            s->soc_data->devices &&
            s->dev_prog_state[s->soc_data->clocks[idx].dev] ==
            TISCI_MSG_VALUE_DEVICE_SW_STATE_ON);
}

/*
 * Whether a clock other than @self takes its rate from HSDIV @n now (with
 * @pll: from any output of @n's PLL) and may not have it changed: it is
 * enabled without TISCI_MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE (TISCI
 * pm/clocks.html SET_FREQ: "if other clocks have their frequency modified
 * due to this message, they also must have the
 * MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE or be disabled"). With @any, enabled or
 * not.
 */
static bool ti_dmsc_clk_node_busy(TIDmscState *s, int self,
                                  const TIDmscClkNode *n, bool pll, bool any)
{
    const TIDmscClkMap *m = s->clk_map;

    for (size_t i = 0; i < m->num_links; i++) {
        const TIDmscClkLink *c = &m->links[i];
        const TIDmscClkNode *cn = &m->nodes[c->node];
        int ci = s->clk_link_idx[i], user;

        if (ci < 0 || ci == self || c->kind == TI_DMSC_LINK_MUX ||
            cn->fixed_hz || cn->pll_dom != n->pll_dom || cn->pll != n->pll ||
            (!pll && cn->hsdiv != n->hsdiv)) {
            continue;
        }
        user = ti_dmsc_clk_user(s, ci);
        if (user < 0 || user == self) {
            continue;
        }
        if (any || (ti_dmsc_clk_enabled(s, user) && !s->clk_allow[user])) {
            return true;
        }
    }
    return false;
}

static uint64_t ti_dmsc_absdiff(uint64_t a, uint64_t b)
{
    return a > b ? a - b : b - a;
}

/*
 * A multiplier and HSDIV divider of @n's PLL that give @target in [min,
 * max] at HSDIV @n (/ @pd): VCO between 1500 MHz (TRM SPRUJ52E
 * 5.4.8.10.1.3: "A PLL VCO frequency must be set to > 1500 MHz", "maximize
 * VCO frequency where possible") and 3200 MHz (TI's PM code, TF-A v2.16
 * drivers/ti/clk/ti_clk_pll_16fft.c l.12: "VCO frequencies from 800 MHz to
 * 3.2 GHz"), the highest VCO among equal results. Only for a PLL that is
 * on and out of bypass; REF_DIV and the post dividers stay.
 * HW-VERIFY(clk): SET_FREQ picks the highest VCO in (1500, 3200] MHz; TI: TRM 5.4.8.10.1.3 "> 1500 MHz, maximize", TF-A ti_clk_pll_16fft.c "800 MHz to 3.2 GHz", the firmware's PLL table is not public; check: SET_FREQ 148.5 MHz on a DSS VP clock, read the PLL's FREQ_CTRL0/1 (0x00690030/34 for MAIN PLL16) and HSDIV_CTRL0
 */
static bool ti_dmsc_clk_pll_pick(TIDmscState *s, const TIDmscClkNode *n,
                                 uint32_t pd, uint64_t min, uint64_t target,
                                 uint64_t max, uint64_t *rate,
                                 uint32_t *field, uint64_t *mult)
{
    void *o = s->clk_reg_opaque;
    uint32_t ctrl = s->clk_reg_read(o, n->pll_dom, n->pll, TI_DMSC_PLL_CTRL);
    uint32_t dc = s->clk_reg_read(o, n->pll_dom, n->pll,
                                  TI_DMSC_PLL_DIV_CTRL);
    uint32_t refdiv = dc & 0x3f;
    uint32_t post = ((dc >> 16) & 7) * ((dc >> 24) & 7);
    uint64_t ref = ti_dmsc_clk_pll_ref(s, n->pll_dom, n->pll);
    bool found = false;

    if ((ctrl & TI_DMSC_PLL_CTRL_BYPASS_EN) ||
        !(ctrl & TI_DMSC_PLL_CTRL_PLL_EN) || !refdiv || !post || !ref ||
        !target || target > UINT32_MAX) {
        return false;
    }
    for (uint32_t d = 128; d >= 1; d--) {
        uint64_t k = (uint64_t)d * pd * (n->hsdiv < 5 ? 1 : post);
        uint64_t vco = target * k, mm, r;

        if (vco <= 1500000000ull || vco > 3200000000ull) {
            continue;
        }
        mm = (((vco * refdiv) << 24) + ref / 2) / ref;
        if ((mm >> 24) < 1 || (mm >> 24) > 0xfff) {
            continue;
        }
        r = (((ref * mm) / refdiv) >> 24) / k;
        if (r < min || r > max) {
            continue;
        }
        if (!found ||
            ti_dmsc_absdiff(r, target) < ti_dmsc_absdiff(*rate, target)) {
            *rate = r;
            *field = d - 1;
            *mult = mm;
            found = true;
        }
    }
    return found;
}

/* What ti_dmsc_clk_engine_pick() chose. */
typedef struct TIDmscClkPick {
    int li;                  /* the clock's own engine link, or -1 */
    int plink;               /* the HSDIV's link to program, or -1 */
    uint32_t field;          /* the divider field */
    bool pll;                /* program the PLL's multiplier too */
    uint64_t mult;           /* M << 24 | FRAC */
} TIDmscClkPick;

/*
 * SET_FREQ and QUERY_FREQ of clock @idx against the registers. A DIV link
 * takes the divider whose rate is in [min, max] and nearest @target. A
 * clock on a PLL HSDIV output (ti_dmsc_clk_hsdiv_source()) takes, as TI's
 * PM code does (TF-A v2.16 ti_clk_pll_16fft.c
 * ti_clk_pll_16fft_hsdiv_set_freq()): the HSDIV divider (1-128) that
 * gives @target exactly; else a new PLL multiplier and divider
 * (ti_dmsc_clk_pll_pick()); else the divider nearest @target in range.
 * The divider changes only if no other clock that runs on that HSDIV is
 * enabled without ALLOW_FREQ_CHANGE (ti_dmsc_clk_node_busy()). Which
 * clocks may change their PLL is TI's clock tree data (the PM code's
 * "modify parent frequency" flag), not public for the J784S4: here the
 * PLL changes only while no other clock at all, enabled or not, takes its
 * rate from any of its outputs (a choice; so the shared PLLs never do).
 * HW-VERIFY(clk): SET_FREQ reprograms the HSDIV of any clock on an HSDIV output, and the PLL only when no other clock at all uses it; TI: pm/clocks SET_FREQ is silent on which clocks may change their parent (closed clock tree data); check: SET_FREQ MCAN0 (245) clk 1 to 40 MHz with all MCANs off, read MAIN_PLL0 HSDIV_CTRL4 0x00680090 (model: 0x8031) and GET_FREQ
 * HW-VERIFY(clk): SET_FREQ on an enabled clock without ALLOW_FREQ_CHANGE ACKs when its present rate is in the range and changes nothing; TI: pm/clocks "will fail on an enabled clock unless ... ALLOW_FREQ_CHANGE", silent on an in-range request; check: SET_DEVICE ON, SET_FREQ around GET_FREQ's value without the flag, see ACK or NAK
 * Otherwise the clock answers its rate if that is in range. With @fixed
 * (the clock itself is enabled without ALLOW_FREQ_CHANGE: "This message
 * will fail on an enabled clock unless MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE is
 * set for the clock") nothing is changed: the rate it has, if in range.
 */
static bool ti_dmsc_clk_engine_pick(TIDmscState *s, int idx, uint64_t min,
                                    uint64_t target, uint64_t max,
                                    uint64_t *rate, TIDmscClkPick *pk,
                                    bool fixed)
{
    int li = ti_dmsc_clk_engine_link(s, idx);
    int pl = ti_dmsc_clk_hsdiv_source(s, idx);
    const TIDmscClkLink *l = li >= 0 ? &s->clk_map->links[li] : NULL;
    bool found = false;

    pk->li = li;
    pk->plink = -1;
    pk->field = 0;
    pk->pll = false;
    if (fixed) {
        *rate = s->clk_rate[idx];
        return *rate >= min && *rate <= max;
    }
    if (pl >= 0) {
        const TIDmscClkLink *p = &s->clk_map->links[pl];
        const TIDmscClkNode *n = &s->clk_map->nodes[p->node];
        uint32_t h = s->clk_reg_read(s->clk_reg_opaque, n->pll_dom, n->pll,
                                     TI_DMSC_PLL_HSDIV_CTRL0 + 4 * n->hsdiv);
        uint32_t cur = h & 0x7f;
        uint32_t pd = p->postdiv ? p->postdiv : 1;
        uint64_t best = 0, prate = 0, mult = 0;
        uint32_t bf = cur, pf = 0;
        bool on = (h & TI_DMSC_PLL_HSDIV_CLKOUT_EN) &&
                  !(h & TI_DMSC_PLL_HSDIV_RESET);

        /* the current divider first: it wins a tie */
        for (uint32_t k = 0; k <= 0x7f; k++) {
            uint32_t f = (cur + k) & 0x7f;
            uint64_t r = ti_dmsc_clk_node_div_hz(s, n, f + 1) / pd;

            if (r < min || r > max) {
                continue;
            }
            if (!found ||
                ti_dmsc_absdiff(r, target) < ti_dmsc_absdiff(best, target)) {
                best = r;
                bf = f;
                found = true;
            }
        }
        found = found && ((bf == cur && on) ||
                          !ti_dmsc_clk_node_busy(s, idx, n, false, false));
        if (!(found && best == target) &&
            !ti_dmsc_clk_node_busy(s, idx, n, true, true) &&
            ti_dmsc_clk_pll_pick(s, n, pd, min, target, max, &prate, &pf,
                                 &mult) &&
            (!found || ti_dmsc_absdiff(prate, target) <
                       ti_dmsc_absdiff(best, target))) {
            *rate = prate;
            pk->field = pf;
            pk->plink = pl;
            pk->pll = true;
            pk->mult = mult;
            return true;
        }
        if (found) {
            *rate = best;
            pk->field = bf;
            pk->plink = pl;
            return true;
        }
    }
    if (!l || l->kind != TI_DMSC_LINK_DIV) {
        *rate = s->clk_rate[idx];
        return *rate >= min && *rate <= max;
    }
    for (uint32_t f = 0; f < (1u << l->width); f++) {
        uint64_t r = ti_dmsc_clk_link_hz(s, l, f);

        if (r < min || r > max) {
            continue;
        }
        if (!found ||
            ti_dmsc_absdiff(r, target) < ti_dmsc_absdiff(*rate, target)) {
            *rate = r;
            pk->field = f;
            found = true;
        }
    }
    return found;
}

/* Program what ti_dmsc_clk_engine_pick() chose, and re-evaluate. */
static void ti_dmsc_clk_engine_apply(TIDmscState *s, const TIDmscClkPick *pk)
{
    const TIDmscClkLink *l = pk->li >= 0 ? &s->clk_map->links[pk->li] : NULL;

    if (!s->clk_reg_write) {
        return;
    }
    if (pk->plink >= 0) {
        const TIDmscClkNode *n =
            &s->clk_map->nodes[s->clk_map->links[pk->plink].node];
        hwaddr base = n->pll * 0x1000;

        if (pk->pll) {
            /*
             * As TI U-Boot's clk-k3-pll.c ti_pll_clk_set_rate(): M, FRAC,
             * and the fractional modulator on only with a fraction.
             */
            bool frac = pk->mult & 0xffffff;

            s->clk_reg_write(s->clk_reg_opaque, n->pll_dom,
                             base + TI_DMSC_PLL_FREQ_CTRL0, pk->mult >> 24,
                             0xfff);
            s->clk_reg_write(s->clk_reg_opaque, n->pll_dom,
                             base + TI_DMSC_PLL_FREQ_CTRL1,
                             pk->mult & 0xffffff, 0xffffff);
            s->clk_reg_write(s->clk_reg_opaque, n->pll_dom,
                             base + TI_DMSC_PLL_CTRL, frac ? 3 : 0, 3);
        }
        /* the divider, its output on (CLKOUT_EN) and out of reset */
        s->clk_reg_write(s->clk_reg_opaque, n->pll_dom,
                         base + TI_DMSC_PLL_HSDIV_CTRL0 + 4 * n->hsdiv,
                         pk->field | TI_DMSC_PLL_HSDIV_CLKOUT_EN,
                         0x7f | TI_DMSC_PLL_HSDIV_CLKOUT_EN |
                         TI_DMSC_PLL_HSDIV_RESET);
    } else if (l && l->kind == TI_DMSC_LINK_DIV) {
        s->clk_reg_write(s->clk_reg_opaque, l->reg_dom, l->reg,
                         pk->field << l->shift,
                         ((1u << l->width) - 1) << l->shift);
    } else {
        return;
    }
    ti_dmsc_clk_engine_eval(s);
}

/*
 * Reset exit with "spl-clocks": the parents and rates TI's R5 SPL sets
 * (the clock map's spl[]), as its SET_CLOCK_PARENT and SET_FREQ would.
 */
static void ti_dmsc_clk_engine_spl(TIDmscState *s)
{
    for (size_t i = 0; i < s->clk_map->num_spl; i++) {
        const TIDmscClkSpl *c = &s->clk_map->spl[i];
        int idx = ti_dmsc_soc_clock_index(s->soc_data, c->dev, c->clk);
        int li = ti_dmsc_clk_engine_link(s, idx);
        TIDmscClkPick pk;
        uint64_t rate;

        if (li < 0) {
            continue;
        }
        if (c->parent &&
            ti_dmsc_soc_clock_has_parent(s->soc_data, idx, c->parent)) {
            s->clk_parent[idx] = c->parent;
            ti_dmsc_clk_engine_parent(s, idx);
        }
        if (c->hz && ti_dmsc_clk_engine_pick(s, idx, c->hz, c->hz, c->hz,
                                             &rate, &pk, false)) {
            ti_dmsc_clk_engine_apply(s, &pk);
        }
        trace_dmsc_clock_rate("SPL", c->dev, c->clk, s->clk_rate[idx]);
    }
}

static size_t ti_dmsc_dev_hosts(const TIDmscState *s);
static uint8_t *ti_dmsc_dev_host(TIDmscState *s, uint16_t id, size_t slot);
static bool ti_dmsc_psc_driven(TIDmscState *s, uint16_t id);
static const TIDmscPscDev *ti_dmsc_psc_dev(TIDmscState *s, uint16_t id);
static void ti_dmsc_r5_mcu0_boot_state(TIDmscState *s);
static void ti_dmsc_psc_sync(TIDmscState *s);
static void ti_dmsc_psc_refresh(void *opaque);

static void ti_dmsc_init_device_states(TIDmscState *s)
{
    const TIDmscSocData *soc = s->soc_data;

    if (soc->devices) {
        /* HW-VERIFY(tisci): at start no host holds any device: GET_DEVICE gives programmed_state AUTO_OFF for every device and current_state OFF unless its LPSCs read on in the PSCs, with context_loss_count 0; clocks start in AUTO at their default parent; TI: silent on the start state (pm/devices describes the messages); the model's choice, since it knows nothing of what ROM, the R5 SPL and U-Boot turned on; check: k3conf dump device at the Linux prompt of an EVM (and GET_DEVICE 0x0201 from the U-Boot prompt for devices Linux never requests, e.g. TIMER8 = 105): compare the states and loss counts with the same dump in the QEMU guest */
        /* Off at reset, see the head of this file. */
        memset(s->dev_hw_state, TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF,
               soc->dev_id_limit);
        memset(s->dev_prog_state, TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF,
               soc->dev_id_limit);
        memset(s->dev_resets, 0, soc->dev_id_limit * sizeof(uint32_t));
        memset(s->dev_host_state, TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF,
               s->vm_num_dev_hosts);
        memset(s->dev_excl, 0, soc->dev_id_limit);
        memset(s->dev_flags, 0, soc->dev_id_limit * sizeof(uint16_t));
        memset(s->dev_ctx_loss, 0, soc->dev_id_limit * sizeof(uint32_t));
        memset(s->dev_was_on, 0, soc->dev_id_limit);
        memset(s->psc_hold, 0, sizeof(s->psc_hold));
        s->psc_synced = false;
    } else {
        for (size_t i = 0; i < soc->dev_id_limit; i++) {
            s->dev_hw_state[i] = TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
            s->dev_prog_state[i] = TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
        }

        s->dev_hw_state[TISCI_DEV_MCU_M4FSS0_CORE0] =
            TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF;
        s->dev_prog_state[TISCI_DEV_MCU_M4FSS0_CORE0] =
            TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF;
    }
    for (size_t i = 0; i < soc->num_clocks; i++) {
        /* HW-VERIFY(clk): TISCI clocks whose rate TI's pages do not give answer GET_FREQ from rules of the model's generator: a generic 200 MHz (about 1200 clocks), 0 Hz for board and external inputs, a rate read from the clock's name or a parent/divider rule for the rest; TI: TISCI 12.02.03 5_soc_doc/j784s4/clocks lists ids and parents without rates; pll_data gives the PLL outputs; TRM SPRUJ52E Table 5-35 "Typical Frequency" covers only the rows matched; check: on a booted EVM run k3conf dump clock (all devices) and the same in the QEMU guest, and diff the two lists: each differing rate of a clock that is not an unconnected board input is a wrong rule */
        s->clk_rate[i] = soc->clocks[i].rate_hz;
        /* HW-VERIFY(clk): every TISCI mux starts on parent index 0 of its parent list, except the 73 muxes for which TRM Table 5-35 gives a Default Mux Value (two differ from 0: MMCSD1 XIN_CLK 141/4 on parent 6, MCU_CPSW0 CPTS_RFT_CLK 63/3 on parent 19); TI: TRM SPRUJ52E Table 5-35 Default Mux Value and sheet 76 reset values for the muxes with a CTRL_MMR select; silent for muxes without a row (the firmware's clock tree data is not public); check: GET_CLOCK_PARENT (0x0103) for the muxes of a device no software has configured yet (from the U-Boot prompt before Linux, or k3conf dump clock on Linux for devices without assigned-clock-parents) and compare the parent with the model's answer for the same dev/clk */
        s->clk_parent[i] = soc->clocks[i].default_parent;
        s->clk_state[i] = TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO;
        s->clk_allow[i] = 0;
    }
    s->m4_running = false;
    if (!s->lpm_resuming) {
        /* a power-on: no low-power context (kept over a low-power exit) */
        s->lpm_ctx_addr = 0;
        s->lpm_ctx_size = 0;
        s->lpm_entered = TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED;
        s->lpm_proc_id = 0;
        s->lpm_core_resume = 0;
        s->lpm_blob_len = 0;
    }
    s->lpm_next = TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED;
    s->lpm_irq_count = 0;
    ti_dmsc_cores_reset(s);
    ti_dmsc_r5_reset(s);
    ti_dmsc_r5_mcu0_boot_state(s);
    ti_dmsc_c7x_reset(s);
}

static const char *ti_dmsc_message_name_from_id(uint16_t msg_id)
{
    switch (msg_id) {
    case TISCI_MSG_GET_DEVICE:
        return "GET_DEVICE";
    case TISCI_MSG_SET_DEVICE:
        return "SET_DEVICE";
    case TISCI_MSG_SET_DEVICE_RESETS:
        return "SET_DEVICE_RESETS";
    case TISCI_MSG_DEVICE_DROP_POWERUP_REF:
        return "DEVICE_DROP_POWERUP_REF";
    case TISCI_MSG_PREPARE_SLEEP:
        return "PREPARE_SLEEP";
    case TISCI_MSG_ENTER_SLEEP:
        return "ENTER_SLEEP";
    case TISCI_MSG_LPM_SAVE_ADDR:
        return "LPM_SAVE_ADDR";
    case TISCI_MSG_MIN_CONTEXT_RESTORE:
        return "MIN_CONTEXT_RESTORE";
    case TISCI_MSG_CORE_RESUME:
        return "CORE_RESUME";
    case TISCI_MSG_LPM_WAKE_REASON:
        return "LPM_WAKE_REASON";
    case TISCI_MSG_SET_IO_ISOLATION:
        return "SET_IO_ISOLATION";
    case TISCI_MSG_LPM_GET_NEXT_SYS_MODE:
        return "LPM_GET_NEXT_SYS_MODE";
    case TISCI_MSG_LPM_ABORT:
        return "LPM_ABORT";
    case TISCI_MSG_LPM_ENCRYPT:
        return "LPM_ENCRYPT";
    case TISCI_MSG_LPM_DECRYPT:
        return "LPM_DECRYPT";
    case TISCI_MSG_GET_SUSPEND_INITIATOR:
        return "GET_SUSPEND_INITIATOR";
    case TISCI_MSG_VERSION:
        return "VERSION";
    case TISCI_MSG_BOOT_NOTIFICATION:
        return "BOOT_NOTIFICATION";
    case TISCI_MSG_BOARD_CONFIG:
        return "BOARD_CONFIG";
    case TISCI_MSG_BOARD_CONFIG_RM:
        return "BOARD_CONFIG_RM";
    case TISCI_MSG_BOARD_CONFIG_SECURITY:
        return "BOARD_CONFIG_SECURITY";
    case TISCI_MSG_BOARD_CONFIG_PM:
        return "BOARD_CONFIG_PM";
    case TISCI_MSG_DM_VERSION:
        return "DM_VERSION";
    case TISCI_MSG_ENABLE_WDT:
        return "ENABLE_WDT";
    case TISCI_MSG_WAKE_RESET:
        return "WAKE_RESET";
    case TISCI_MSG_WAKE_REASON:
        return "WAKE_REASON";
    case TISCI_MSG_GOODBYE:
        return "GOODBYE";
    case TISCI_MSG_SYS_RESET:
        return "SYS_RESET";
    case TISCI_MSG_QUERY_MSMC:
        return "QUERY_MSMC";
    case TISCI_MSG_GET_TRACE_CONFIG:
        return "GET_TRACE_CONFIG";
    case TISCI_MSG_QUERY_FW_CAPS:
        return "QUERY_FW_CAPS";
    case TISCI_MSG_SET_CLOCK:
        return "SET_CLOCK";
    case TISCI_MSG_GET_CLOCK:
        return "GET_CLOCK";
    case TISCI_MSG_SET_CLOCK_PARENT:
        return "SET_CLOCK_PARENT";
    case TISCI_MSG_GET_CLOCK_PARENT:
        return "GET_CLOCK_PARENT";
    case TISCI_MSG_GET_NUM_CLOCK_PARENTS:
        return "GET_NUM_CLOCK_PARENTS";
    case TISCI_MSG_SET_FREQ:
        return "SET_FREQ";
    case TISCI_MSG_QUERY_FREQ:
        return "QUERY_FREQ";
    case TISCI_MSG_GET_FREQ:
        return "GET_FREQ";
    case TISCI_MSG_RM_IRQ_SET:
        return "RM_IRQ_SET";
    case TISCI_MSG_RM_IRQ_RELEASE:
        return "RM_IRQ_RELEASE";
    case TISCI_MSG_RM_GET_RESOURCE_RANGE:
        return "RM_GET_RESOURCE_RANGE";
    case TISCI_MSG_RM_RING_CFG:
        return "RM_RING_CFG";
    case TISCI_MSG_RM_UDMAP_TX_CH_CFG:
        return "RM_UDMAP_TX_CH_CFG";
    case TISCI_MSG_RM_UDMAP_RX_CH_CFG:
        return "RM_UDMAP_RX_CH_CFG";
    case TISCI_MSG_RM_UDMAP_FLOW_CFG:
        return "RM_UDMAP_FLOW_CFG";
    case TISCI_MSG_RM_PSIL_PAIR:
        return "RM_PSIL_PAIR";
    case TISCI_MSG_RM_PSIL_UNPAIR:
        return "RM_PSIL_UNPAIR";
    case TISCI_MSG_RM_RING_MON_CFG:
        return "RM_RING_MON_CFG";
    case TISCI_MSG_RM_UDMAP_FLOW_SIZE_THRESH_CFG:
        return "RM_UDMAP_FLOW_SIZE_THRESH_CFG";
    case TISCI_MSG_RM_UDMAP_GCFG_CFG:
        return "RM_UDMAP_GCFG_CFG";
    case TISCI_MSG_RM_PSIL_READ:
        return "RM_PSIL_READ";
    case TISCI_MSG_RM_PSIL_WRITE:
        return "RM_PSIL_WRITE";
    case TISCI_MSG_RM_UDMAP_TX_MULTI_CH_CFG:
        return "RM_UDMAP_TX_MULTI_CH_CFG";
    case TISCI_MSG_RM_UDMAP_FLOW_DELEGATE:
        return "RM_UDMAP_FLOW_DELEGATE";
    case TISCI_MSG_RM_PSIL_MULTI_CH_WRITE:
        return "RM_PSIL_MULTI_CH_WRITE";
    case TISCI_MSG_RM_PROXY_CFG:
        return "RM_PROXY_CFG";
    case TISCI_MSG_PROC_REQUEST:
        return "PROC_REQUEST";
    case TISCI_MSG_PROC_RELEASE:
        return "PROC_RELEASE";
    case TISCI_MSG_PROC_HANDOVER:
        return "PROC_HANDOVER";
    case TISCI_MSG_SET_CONFIG:
        return "SET_CONFIG";
    case TISCI_MSG_SET_CTRL:
        return "SET_CTRL";
    case TISCI_MSG_GET_STATUS:
        return "GET_STATUS";
    case TISCI_MSG_WAIT_PROC_BOOT_STATUS:
        return "WAIT_PROC_BOOT_STATUS";
    case TISCI_MSG_PROC_AUTH_BOOT_IMAGE:
        return "PROC_AUTH_BOOT_IMAGE";
    case TISCI_MSG_PROC_REPLAY_CERT:
        return "PROC_REPLAY_CERT";
    case TISCI_MSG_FWL_SET:
        return "FWL_SET";
    case TISCI_MSG_FWL_GET:
        return "FWL_GET";
    case TISCI_MSG_CONFIGURE_ISC_IDS:
        return "CONFIGURE_ISC_IDS";
    case TISCI_MSG_FWL_CHANGE_OWNER:
        return "FWL_CHANGE_OWNER";
    case TISCI_MSG_INIT_FWL_DEVGRP:
        return "INIT_FWL_DEVGRP";
    case TISCI_MSG_ALLOW_FWL_CTRL_READ:
        return "ALLOW_FWL_CTRL_READ";
    case TISCI_MSG_FORBID_FWL_CTRL_READ:
        return "FORBID_FWL_CTRL_READ";
    case TISCI_MSG_SA2UL_GET_DKEK:
        return "SA2UL_GET_DKEK";
    case TISCI_MSG_READ_SWREV:
        return "READ_SWREV";
    case TISCI_MSG_GET_SOC_UID:
        return "GET_SOC_UID";
    case TISCI_MSG_READ_KEYCNT_KEYREV:
        return "READ_KEYCNT_KEYREV";
    case TISCI_MSG_READ_OTP_MMR:
        return "READ_OTP_MMR";
    case TISCI_MSG_WRITE_OTP_ROW:
        return "WRITE_OTP_ROW";
    case TISCI_MSG_LOCK_OTP_ROW:
        return "LOCK_OTP_ROW";
    case TISCI_MSG_SOFT_LOCK_OTP_WRITE_GLOBAL:
        return "SOFT_LOCK_OTP_WRITE_GLOBAL";
    case TISCI_MSG_GET_OTP_ROW_LOCK_STATUS:
        return "GET_OTP_ROW_LOCK_STATUS";
    case TISCI_MSG_WRITE_SWREV:
        return "WRITE_SWREV";
    case TISCI_MSG_WRITE_KEYREV:
        return "WRITE_KEYREV";
    default:
        return "UNKNOWN";
    }
}

/*
 * The DMSC has no MMIO. Sec-proxy calls us, when a client commits the last
 * word of a request data window.
 */
static void ti_dmsc_handle_one(TIDmscClient *client, uint16_t thread_id,
                               const uint32_t *words, size_t nwords,
                               bool overrides);
static void ti_dmsc_lpm_irq_note(TIDmscState *s, const TISciMsgHdr *hdr,
                                 const uint32_t *words, size_t nwords);

/*
 * Push a response to the client's TX thread. Secure hosts carry a 4-byte
 * {u16 checksum; u16 reserved} prefix before TISciMsgHdr. The checksum word
 * is present in the transport, but not validated by this model.
 *
 * TI_SCI_FLAG_REQ_GENERIC_NORESPONSE is handled here too. The handlers run
 * still for side effects, but replies are suppressed unless AOP was set.
 */
/* Push an answer, framed for the client, to thread tx_thread of sp. */
static size_t ti_dmsc_client_push(TIDmscClient *client, TISecProxyState *sp,
                                  uint16_t tx_thread, const void *msg,
                                  size_t nbytes)
{
    const uint32_t *words = msg;
    const TISciMsgHdr *rhdr = msg;

    if (!client->cur_req_wants_resp) {
        return nbytes;
    }

    trace_dmsc_response(tx_thread, rhdr->type, rhdr->seq,
                        rhdr->flags, nbytes);

    if (client->secure) {
        uint32_t buf[TI_DMSC_MAX_WORDS + 1] = {0};

        /*
         * Control the sec-proxy payload limit, not only the local scratch
         * buffer. The scratch buffer has the extra secure-prefix word.
         */
        if (nbytes + sizeof(uint32_t) > TI_DMSC_SEC_PROXY_PAYLOAD_MAX) {
            qemu_log_mask(
                LOG_GUEST_ERROR,
                "ti-dmsc: secure response too large (%zu bytes), dropping\n",
                nbytes);
            return 0;
        }

        memcpy((uint8_t *)buf + sizeof(uint32_t), words, nbytes);
        return ti_sec_proxy_push_msg(sp, tx_thread, buf,
                                     nbytes + sizeof(uint32_t));
    }

    if (nbytes > TI_DMSC_SEC_PROXY_PAYLOAD_MAX) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: response too large (%zu bytes), dropping\n",
                      nbytes);
        return 0;
    }

    return ti_sec_proxy_push_msg(sp, tx_thread, words, nbytes);
}

static size_t ti_dmsc_client_respond(TIDmscClient *client, const void *msg,
                                     size_t nbytes)
{
    return ti_dmsc_client_push(client, client->sp, client->tx_thread_id, msg,
                               nbytes);
}

/*
 * Queue TISCI_MSG_BOOT_NOTIFICATION for secure boot hosts. SYSFW sends this
 * unsolicited message once it is ready on the host response thread.
 *
 * Re-arm it on every reset: sec-proxy reset leaves thread slots alone. Reset
 * the outbound counter first, since pushes only increment it.
 */
static void ti_dmsc_send_boot_notification(TIDmscClient *client)
{
    TIDmscState *s = client->dmsc;
    TISecProxyState *sp = client->sp;
    uint16_t thread = client->tx_thread_id;
    TISciMsgHdr notif = {0};

    /*
     * A client of the second proxy (J784S4: TI's R5 SPL on the MCU NAVSS
     * proxy) gets it on the boot proxy's thread, or not at all.
     */
    if (sp != s->sec_proxy) {
        if (!s->sec_proxy_boot) {
            return;
        }
        sp = s->sec_proxy_boot;
        thread = s->boot_notify_thread;
    }

    notif.type = TISCI_MSG_BOOT_NOTIFICATION;
    notif.host = TISCI_HOST_ID_DMSC;
    notif.seq = 0;
    notif.flags = 0;

    ti_sec_proxy_reset_thread_count(sp, thread);

    /*
     * This is unsolicited, so ignore no-response state of the previous
     * request and force delivery.
     */
    client->cur_req_wants_resp = true;

    if (!ti_dmsc_client_push(client, sp, thread, &notif, sizeof(notif))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push BOOT_NOTIFICATION into "
                      "sec-proxy thread=%u\n", thread);
    }
}

/* One LOG_UNIMP line per message type the model doesn't answer. */
static void ti_dmsc_log_unimp(TIDmscState *s, uint16_t type, const char *why)
{
    if (!test_and_set_bit(type, s->unimp_logged)) {
        qemu_log_mask(LOG_UNIMP,
                      "ti-dmsc: message type 0x%04x (%s) not implemented "
                      "(%s), answered with NAK\n",
                      type, ti_dmsc_message_name_from_id(type), why);
    }
}

/*
 * Header-only NAK. It unblocks callers, which wait for a response, instead
 * of leaving them to time out.
 */
static void ti_dmsc_nak(TIDmscClient *client, const TISciMsgHdr *hdr,
                        const char *why)
{
    TISciMsgHdr resp = *hdr;

    trace_dmsc_nak(hdr->type, ti_dmsc_message_name_from_id(hdr->type),
                   hdr->seq, why);
    client->dmsc->lpm_last_nak = true;
    resp.flags = 0;
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push NAK response into sec-proxy "
                      "thread=%u\n",
                      client->tx_thread_id);
    }
}

/* The queue's free slots are the credits of the client's write thread. */
static void ti_dmsc_client_credits(TIDmscClient *client)
{
    ti_sec_proxy_set_credits(client->sp, client->rx_thread_id,
                             client->queue_depth - client->queue_count);
}

/* Drop the oldest queued request; with s->lock held. */
static void ti_dmsc_client_dequeue(TIDmscClient *client)
{
    client->queue_count--;
    memmove(client->queue_words[0], client->queue_words[1],
            client->queue_count * sizeof(client->queue_words[0]));
    memmove(&client->queue_nwords[0], &client->queue_nwords[1],
            client->queue_count * sizeof(client->queue_nwords[0]));
    memset(client->queue_words[client->queue_count], 0,
           sizeof(client->queue_words[0]));
    client->queue_nwords[client->queue_count] = 0;
    ti_dmsc_client_credits(client);
}

static void ti_dmsc_client_clear(TIDmscClient *client)
{
    client->queue_count = 0;
    memset(client->queue_words, 0, sizeof(client->queue_words));
    memset(client->queue_nwords, 0, sizeof(client->queue_nwords));
    ti_dmsc_client_credits(client);
}

/*
 * Bottom half: handle the queued messages, in order, outside MMIO context.
 * Not while the VM is stopped: the firmware's core stops with the rest of
 * the SoC, so requests committed then (from qtest or a debugger) wait in
 * the queue, and a migration of a stopped VM carries them (subsection
 * ti-dmsc/client/queue). ti_dmsc_vm_change() runs it again at the start.
 */
static bool ti_dmsc_wait_pending(TIDmscClient *client,
                                 const uint32_t *words, size_t nwords);

static void ti_dmsc_bh(void *opaque)
{
    TIDmscState *s = opaque;
    uint32_t local_words[TI_DMSC_MAX_WORDS];

    if (!runstate_is_running()) {
        return;
    }

    while (true) {
        TIDmscClient *client = NULL;
        size_t local_nwords = 0;
        uint16_t tid = 0;

        /* Fields past a short request read as zero, not stale stack. */
        memset(local_words, 0, sizeof(local_words));

        qemu_mutex_lock(&s->lock);
        for (uint32_t i = 0; i < s->num_clients; i++) {
            if (s->clients[i].queue_count) {
                client = &s->clients[i];
                break;
            }
        }
        if (!client) {
            qemu_mutex_unlock(&s->lock);
            return;
        }

        tid = client->rx_thread_id;
        local_nwords = MIN(client->queue_nwords[0], TI_DMSC_MAX_WORDS);
        memcpy(local_words, client->queue_words[0],
               local_nwords * sizeof(uint32_t));
        /*
         * A WAIT_PROC_BOOT_STATUS still polling stays at the head of its
         * queue and holds the others, as the firmware handles one message
         * at a time; its timer runs this again.
         */
        if (ti_dmsc_wait_pending(client, local_words, local_nwords)) {
            qemu_mutex_unlock(&s->lock);
            return;
        }
        ti_dmsc_client_dequeue(client);
        qemu_mutex_unlock(&s->lock);

        ti_dmsc_handle_one(client, tid, local_words, local_nwords, true);
    }
}

static void ti_dmsc_vm_change(void *opaque, bool running, RunState state)
{
    TIDmscState *s = opaque;

    if (running) {
        qemu_bh_schedule(s->bh);
    }
}

/*
 * Sec-proxy calls this, when a client commits a message on our RX thread.
 */
static void ti_dmsc_sec_proxy_cb(void *opaque, uint16_t thread_id,
                                 const uint32_t *words, size_t nwords)
{
    TIDmscClient *client = opaque;
    TIDmscState *s = client->dmsc;

    if (thread_id != client->rx_thread_id) {
        return;
    }

    qemu_mutex_lock(&s->lock);
    if (client->queue_count >= client->queue_depth) {
        /* Not reached through the secure proxy, which has no credit left. */
        qemu_mutex_unlock(&s->lock);
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: thread %u: %u requests queued, the "
                      "thread's depth: message dropped\n",
                      thread_id, client->queue_depth);
        return;
    }
    if (nwords > TI_DMSC_MAX_WORDS) {
        nwords = TI_DMSC_MAX_WORDS;
    }
    memcpy(client->queue_words[client->queue_count], words,
           nwords * sizeof(uint32_t));
    client->queue_nwords[client->queue_count] = nwords;
    client->queue_count++;
    ti_dmsc_client_credits(client);
    qemu_mutex_unlock(&s->lock);

    qemu_bh_schedule(s->bh);
}

/*
 * Configurable behaviour ("tisci-override"). A request held back by a
 * delay override, with its words as committed (secure prefix included).
 */
/*
 * MCU or WKUP domain by TISCI device name (TI's TISCI doc 12.02.03,
 * J784S4 devices page: the MCU and WKUP devices are the ones named
 * MCU_* and WKUP_*); everything else is the MAIN domain.
 */
bool ti_dmsc_dev_is_main(const TIDmscState *s, uint16_t id)
{
    const TIDmscSocData *soc = s->soc_data;

    for (size_t i = 0; soc->devices && i < soc->num_devices; i++) {
        if (soc->devices[i].id == id) {
            const char *n = soc->devices[i].name;

            return !g_str_has_prefix(n, "MCU_") &&
                   !g_str_has_prefix(n, "WKUP_");
        }
    }
    return false;
}

bool ti_dmsc_dev_reset_isolated(TIDmscState *s, uint16_t id)
{
    const TIDmscPscDev *e;

    if (!s->soc_data->devices || !ti_dmsc_psc_driven(s, id)) {
        return false;
    }
    for (e = ti_dmsc_psc_dev(s, id);
         e < s->psc_devs + s->num_psc_devs && e->dev == id; e++) {
        if (!ti_k3_psc_module_reset_iso(s->psc[e->psc], e->lpsc)) {
            return false;
        }
    }
    return true;
}

/*
 * A MAIN-domain reset (PORz, SW_MAIN_POR, SW_MAIN_WARMRST; TRM SPRUJ52E
 * Table 5-29, 5.3.7.4): the MAIN devices' state and their clocks back to
 * reset, the A72 cores' and the MAIN R5 cores' processor state too, the
 * requests queued on the main secure proxy dropped. The MCU and WKUP
 * devices, the MCU R5 cores and the clients on the MCU proxy keep theirs.
 * The firmware's own TISCI service runs on (the DMSC is in WKUP).
 */
void ti_dmsc_main_reset(TIDmscState *s)
{
    const TIDmscSocData *soc = s->soc_data;

    if (!soc->devices) {
        return;
    }
    /* "was on" as the PSCs had it, the start state's devices included */
    ti_dmsc_psc_sync(s);
    qemu_mutex_lock(&s->lock);
    for (size_t i = 0; i < soc->num_devices; i++) {
        uint16_t id = soc->devices[i].id;

        /*
         * A device whose LPSCs a MAIN warm reset left alone (MDCTL.RESETISO,
         * TRM SPRUJ52E 5.3.7.5 step 3; the PSCs reset first and keep them
         * only then) keeps its state, hosts, flags and clocks.
         */
        if (ti_dmsc_dev_is_main(s, id) &&
            !ti_dmsc_dev_reset_isolated(s, id)) {
            /* the reset takes their context (the PSCs reset with MAIN) */
            if (s->dev_was_on[id] ||
                (!ti_dmsc_psc_driven(s, id) && s->dev_hw_state[id] ==
                 TISCI_MSG_VALUE_DEVICE_HW_STATE_ON)) {
                s->dev_ctx_loss[id]++;
            }
            s->dev_was_on[id] = 0;
            s->dev_hw_state[id] = TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF;
            s->dev_prog_state[id] = TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF;
            s->dev_resets[id] = 0;
            memset(ti_dmsc_dev_host(s, id, 0),
                   TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF,
                   ti_dmsc_dev_hosts(s));
            s->dev_excl[id] = 0;
            s->dev_flags[id] = 0;
        }
    }
    for (size_t i = 0; i < soc->num_clocks; i++) {
        if (ti_dmsc_dev_is_main(s, soc->clocks[i].dev) &&
            !ti_dmsc_dev_reset_isolated(s, soc->clocks[i].dev)) {
            s->clk_rate[i] = soc->clocks[i].rate_hz;
            s->clk_parent[i] = soc->clocks[i].default_parent;
            s->clk_state[i] = TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO;
            s->clk_allow[i] = 0;
        }
    }
    ti_dmsc_cores_reset(s);
    ti_dmsc_r5_main_reset(s);
    ti_dmsc_c7x_reset(s);
    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (s->clients[i].sp != s->sec_proxy_mcu) {
            ti_dmsc_client_clear(&s->clients[i]);
        }
    }
    /* the MAIN PSCs reset: hold and "was on" taken again at the next use */
    s->psc_synced = false;
    qemu_mutex_unlock(&s->lock);
    if (s->clk_map) {
        ti_dmsc_clk_engine_eval(s);
        ti_dmsc_clk_outs_update(s, true);
    }
}

static TISciMsgHdr ti_dmsc_set_resp_flags(TISciMsgHdr *req_hdr,
                                          int add_flags);

struct TIDmscDelayed {
    TIDmscState *s;
    TIDmscClient *client;
    uint16_t thread_id;
    uint32_t words[TI_DMSC_MAX_WORDS];
    size_t nwords;
    QEMUTimer *timer;
    QTAILQ_ENTRY(TIDmscDelayed) next;
};

static void ti_dmsc_delayed_free(TIDmscState *s, TIDmscDelayed *d)
{
    QTAILQ_REMOVE(&s->delayed, d, next);
    timer_free(d->timer);
    g_free(d);
}

/* A reset or finalize: the firmware forgets the requests it held. */
static void ti_dmsc_delayed_drop_all(TIDmscState *s)
{
    TIDmscDelayed *d, *tmp;

    QTAILQ_FOREACH_SAFE(d, &s->delayed, next, tmp) {
        ti_dmsc_delayed_free(s, d);
    }
}

static void ti_dmsc_delayed_fire(void *opaque)
{
    TIDmscDelayed *d = opaque;
    TIDmscState *s = d->s;
    TIDmscClient *client = d->client;
    uint32_t words[TI_DMSC_MAX_WORDS];
    uint16_t tid = d->thread_id;
    size_t nwords = d->nwords;

    memcpy(words, d->words, sizeof(words));
    ti_dmsc_delayed_free(s, d);
    ti_dmsc_handle_one(client, tid, words, nwords, false);
}

static const char *const ti_dmsc_override_names[] = {
    [TI_DMSC_OVR_ACK] = "ack",
    [TI_DMSC_OVR_NAK] = "nak",
    [TI_DMSC_OVR_DROP] = "drop",
    [TI_DMSC_OVR_DELAY] = "delay",
};

static const TIDmscOverride *ti_dmsc_override_find(TIDmscState *s,
                                                   uint16_t type)
{
    for (uint32_t i = 0; i < s->num_overrides; i++) {
        if (s->overrides[i].type == type) {
            return &s->overrides[i];
        }
    }
    return NULL;
}

/*
 * Apply the override of hdr's type, if any: true if it answered (or
 * dropped, or held back) the request, false to run the handler.
 */
static bool ti_dmsc_apply_override(TIDmscClient *client, TISciMsgHdr *hdr,
                                   uint16_t thread_id, const uint32_t *words,
                                   size_t nwords)
{
    TIDmscState *s = client->dmsc;
    TIDmscOverride *o = (TIDmscOverride *)ti_dmsc_override_find(s, hdr->type);
    TISciMsgHdr resp;
    TIDmscDelayed *d;

    if (!o) {
        return false;
    }
    o->hits++;
    trace_dmsc_override(hdr->type, ti_dmsc_message_name_from_id(hdr->type),
                        hdr->host, hdr->seq,
                        ti_dmsc_override_names[o->action], o->delay_us,
                        o->hits);
    switch (o->action) {
    case TI_DMSC_OVR_ACK:
        resp = ti_dmsc_set_resp_flags(hdr, 0);
        ti_dmsc_client_respond(client, &resp, sizeof(resp));
        return true;
    case TI_DMSC_OVR_NAK:
        ti_dmsc_nak(client, hdr, "tisci-override");
        return true;
    case TI_DMSC_OVR_DROP:
        return true;
    case TI_DMSC_OVR_DELAY:
        d = g_new0(TIDmscDelayed, 1);
        d->s = s;
        d->client = client;
        d->thread_id = thread_id;
        d->nwords = MIN(nwords, TI_DMSC_MAX_WORDS);
        memcpy(d->words, words, d->nwords * sizeof(uint32_t));
        d->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_dmsc_delayed_fire, d);
        QTAILQ_INSERT_TAIL(&s->delayed, d, next);
        timer_mod(d->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)o->delay_us * SCALE_US);
        return true;
    }
    g_assert_not_reached();
}

/* A message type by number (0x0002, 2) or by name (VERSION, version). */
static bool ti_dmsc_parse_msg_type(const char *str, uint16_t *type)
{
    uint64_t v;

    if (!qemu_strtou64(str, NULL, 0, &v)) {
        if (v > 0xffff) {
            return false;
        }
        *type = v;
        return true;
    }
    for (uint32_t t = 0; t <= 0xffff; t++) {
        const char *name = ti_dmsc_message_name_from_id(t);

        if (strcmp(name, "UNKNOWN") && !g_ascii_strcasecmp(name, str)) {
            *type = t;
            return true;
        }
    }
    return false;
}

/* Entries of a list property: separated by ',', ';' or white space. */
static gchar **ti_dmsc_split_list(const char *spec)
{
    gchar **parts = g_strsplit_set(spec ? spec : "", ",; \t\n", -1);
    gchar **out = g_new0(gchar *, g_strv_length(parts) + 1);
    size_t n = 0;

    for (gchar **p = parts; *p; p++) {
        if (**p) {
            out[n++] = g_strdup(*p);
        }
    }
    g_strfreev(parts);
    return out;
}

/*
 * "TYPE:ack", "TYPE:nak", "TYPE:drop", "TYPE:delay=US", or "TYPE:none"
 * (no override); a later entry of a type replaces an earlier one.
 */
static bool ti_dmsc_parse_overrides(const char *spec, TIDmscOverride **out,
                                    uint32_t *num, Error **errp)
{
    g_auto(GStrv) ents = ti_dmsc_split_list(spec);
    g_autofree TIDmscOverride *o = g_new0(TIDmscOverride,
                                          g_strv_length(ents) + 1);
    uint32_t n = 0;

    for (gchar **e = ents; *e; e++) {
        g_autofree char *tstr = g_strdup(*e);
        char *act = strchr(tstr, ':');
        TIDmscOverride ov = { 0 };
        uint32_t i;
        uint64_t us;
        bool none = false;

        if (!act) {
            error_setg(errp, "tisci-override: '%s' is not TYPE:ACTION", *e);
            return false;
        }
        *act++ = 0;
        if (!ti_dmsc_parse_msg_type(tstr, &ov.type)) {
            error_setg(errp, "tisci-override: '%s' is not a message type",
                       tstr);
            return false;
        }
        if (!g_ascii_strcasecmp(act, "ack")) {
            ov.action = TI_DMSC_OVR_ACK;
        } else if (!g_ascii_strcasecmp(act, "nak")) {
            ov.action = TI_DMSC_OVR_NAK;
        } else if (!g_ascii_strcasecmp(act, "drop")) {
            ov.action = TI_DMSC_OVR_DROP;
        } else if (!g_ascii_strcasecmp(act, "none")) {
            none = true;
        } else if (!g_ascii_strncasecmp(act, "delay=", 6) &&
                   !qemu_strtou64(act + 6, NULL, 0, &us) &&
                   us <= UINT32_MAX) {
            ov.action = TI_DMSC_OVR_DELAY;
            ov.delay_us = us;
        } else {
            error_setg(errp, "tisci-override: '%s' is not ack, nak, drop, "
                       "delay=US or none", act);
            return false;
        }
        for (i = 0; i < n && o[i].type != ov.type; i++) {
        }
        if (none) {
            if (i < n) {
                memmove(&o[i], &o[i + 1], (n - i - 1) * sizeof(o[0]));
                n--;
            }
            continue;
        }
        o[i] = ov;
        if (i == n) {
            n++;
        }
    }
    *out = g_steal_pointer(&o);
    *num = n;
    return true;
}

static char *ti_dmsc_get_override(Object *obj, Error **errp)
{
    TIDmscState *s = TI_DMSC(obj);
    GString *str = g_string_new("");

    for (uint32_t i = 0; i < s->num_overrides; i++) {
        const TIDmscOverride *o = &s->overrides[i];

        g_string_append_printf(str, "%s0x%04x:%s", i ? "," : "", o->type,
                               ti_dmsc_override_names[o->action]);
        if (o->action == TI_DMSC_OVR_DELAY) {
            g_string_append_printf(str, "=%u", o->delay_us);
        }
    }
    return g_string_free(str, false);
}

/*
 * Replaces the whole list; requests already held back by a delay keep
 * their time. Settable before realize and at run time (qom-set).
 */
static void ti_dmsc_set_override(Object *obj, const char *value, Error **errp)
{
    TIDmscState *s = TI_DMSC(obj);
    TIDmscOverride *o;
    uint32_t n;

    if (!ti_dmsc_parse_overrides(value, &o, &n, errp)) {
        return;
    }
    g_free(s->overrides);
    s->overrides = o;
    s->num_overrides = n;
    g_free(s->override_spec);
    s->override_spec = g_strdup(value);
}

/* Dispatch one committed TISCI message, overrides first if @overrides. */
/*
 * Messages TI's TISCI 12.02.03 pages mark "Secure Queue Only? Yes" in
 * their Usage table (TISCI_header "Message Eligibility": only accepted
 * over a secure host's transport) among those the model answers:
 * boardcfg/BOARDCFG.html (BOARD_CONFIG), BOARDCFG_SEC.html
 * (BOARD_CONFIG_SECURITY), pm/lpm.html (ENTER_SLEEP, MIN_CONTEXT_RESTORE,
 * LPM_SAVE_ADDR), security/dkek_management.html (SET_DKEK, RELEASE_DKEK,
 * GET_DKEK), security/otp_revision.html (READ_SWREV, READ_KEYCNT_KEYREV,
 * WRITE_SWREV, WRITE_KEYREV), security/extended_otp.html (READ_OTP_MMR,
 * WRITE_OTP_ROW, LOCK_OTP_ROW, SOFT_LOCK_OTP_WRITE_GLOBAL,
 * GET_OTP_ROW_LOCK_STATUS). Checked on
 * the clients with a TISCI host ("rx-thread-hosts", the J784S4).
 */
static bool ti_dmsc_secure_only(uint16_t type)
{
    switch (type) {
    case TISCI_MSG_BOARD_CONFIG:
    case TISCI_MSG_BOARD_CONFIG_SECURITY:
    case TISCI_MSG_ENTER_SLEEP:
    case 0x0308:    /* TISCI_MSG_MIN_CONTEXT_RESTORE, pm/lpm.html */
    case TISCI_MSG_LPM_SAVE_ADDR:
    case TISCI_MSG_SA2UL_GET_DKEK:
    case TISCI_MSG_SA2UL_SET_DKEK:
    case TISCI_MSG_SA2UL_RELEASE_DKEK:
    case TISCI_MSG_READ_SWREV:
    case TISCI_MSG_READ_KEYCNT_KEYREV:
    case TISCI_MSG_WRITE_SWREV:
    case TISCI_MSG_WRITE_KEYREV:
    case TISCI_MSG_READ_OTP_MMR:
    case TISCI_MSG_WRITE_OTP_ROW:
    case TISCI_MSG_LOCK_OTP_ROW:
    case TISCI_MSG_SOFT_LOCK_OTP_WRITE_GLOBAL:
    case TISCI_MSG_GET_OTP_ROW_LOCK_STATUS:
    case TISCI_MSG_SEC_HANDOVER:    /* the security handover page */
        return true;
    }
    return false;
}

/*
 * No RM service before the RM board configuration (TISCI 3_boardcfg
 * BOARDCFG_RM): the resource management
 * requests (0x1000-0x1fff: IRQ, ring, UDMAP, PSI-L, proxy, resource
 * range) are NAKed until BOARD_CONFIG_RM was acknowledged. The machines
 * start with it in ("rm-bcfg-standin", on: QEMU stands in for the boot
 * chain that brings it), so this shows only with the property off.
 */
static bool ti_dmsc_rm_before_bcfg(TIDmscState *s, uint16_t type)
{
    return !s->rm_bcfg_in && (type & 0xf000) == 0x1000;
}

static void ti_dmsc_handle_one(TIDmscClient *client, uint16_t thread_id,
                               const uint32_t *words, size_t nwords,
                               bool overrides)
{
    const uint32_t *committed = words;
    size_t committed_nwords = nwords;
    TIDmscState *s = client->dmsc;

    if (!s->sec_proxy) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: No sec-proxy linked, dropping message\n");
        return;
    }

    size_t hdr_words = sizeof(TISciMsgHdr) / sizeof(uint32_t);
    size_t min_words = hdr_words + (client->secure ? 1 : 0);

    if (nwords < min_words) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Short message (words=%zu), dropping\n", nwords);
        return;
    }

    if (client->secure) {
        /*
         * Secure R5 clients prepend a checksum/reserved word before
         * TISciMsgHdr. Drop it before we cast payloads.
         */
        words += 1;
        nwords -= 1;
    }

    TISciMsgHdr hdr = {0};
    memcpy(&hdr, words, MIN(sizeof(hdr), nwords * sizeof(uint32_t)));

    /*
     * Remember AOP before dispatch. ti_dmsc_client_respond() uses it to
     * suppress replies for requests with TI_SCI_FLAG_REQ_GENERIC_NORESPONSE.
     */
    client->cur_req_wants_resp = (hdr.flags & TISCI_MSG_FLAG_AOP) != 0;

    trace_dmsc_request(thread_id, hdr.type,
                       ti_dmsc_message_name_from_id(hdr.type), hdr.host,
                       ti_dmsc_host_name(s, hdr.host), hdr.seq, hdr.flags,
                       nwords > 2 ? words[2] : 0, nwords > 3 ? words[3] : 0,
                       nwords > 4 ? words[4] : 0);

    if (overrides && ti_dmsc_apply_override(client, &hdr, thread_id,
                                            committed, committed_nwords)) {
        return;
    }

    /* HW-VERIFY(tisci): a request whose header host field is not the host that owns the secure proxy thread it came in on (another host's id, or an id not in the host table) is NAKed; TI: TISCI_header: "The host field must contain a value ... that corresponds to the host actually sending the message"; what the firmware does otherwise is not written (the test-writer's reading, low confidence); check: from the A72 (U-Boot or a Linux test module) send VERSION (0x0002) on A72_2's low-priority thread 13 with host 10 and then host 99 in the header, flags AOP: a response with the ACK flag (bit 1) clear, or no response, means the model is right; an ACK means the firmware does not police the field */
    if (client->host && hdr.host != client->host) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: thread %u belongs to host "
                      "%u, the header names host %u: NAK\n", thread_id,
                      client->host, hdr.host);
        ti_dmsc_nak(client, &hdr, "host is not the thread's host");
        return;
    }
    if (client->host && !client->secure && ti_dmsc_secure_only(hdr.type)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: message 0x%04x (%s) is "
                      "for secure queues only, sent by non-secure host %u: "
                      "NAK\n", hdr.type,
                      ti_dmsc_message_name_from_id(hdr.type), hdr.host);
        ti_dmsc_nak(client, &hdr, "secure queue only");
        return;
    }

    if (ti_dmsc_rm_before_bcfg(s, hdr.type)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: message 0x%04x (%s) from "
                      "host %u before BOARD_CONFIG_RM: NAK\n", hdr.type,
                      ti_dmsc_message_name_from_id(hdr.type), hdr.host);
        ti_dmsc_nak(client, &hdr, "no RM board configuration yet");
        return;
    }

    if (hdr.type < ARRAY_SIZE(s->msg_handler) && s->msg_handler[hdr.type]) {
        s->lpm_last_nak = false;
        s->msg_handler[hdr.type](client, &hdr, thread_id, words, nwords);
        if ((hdr.type == TISCI_MSG_RM_IRQ_SET ||
             hdr.type == TISCI_MSG_RM_IRQ_RELEASE) && !s->lpm_last_nak) {
            ti_dmsc_lpm_irq_note(s, &hdr, words, nwords);
        }
        return;
    }

    trace_dmsc_unsupported_message(ti_dmsc_message_name_from_id(hdr.type),
                                   hdr.type, ti_dmsc_host_name(s, hdr.host),
                                   thread_id);
    ti_dmsc_log_unimp(s, hdr.type, "no handler");
    /* HW-VERIFY(tisci): a request whose type the firmware does not serve is answered with a NAK (a response without the ACK flag) when a response is asked, never left unanswered: so for the ids TISCI marks RESERVED (0x1100-0x1103, 0x1206, 0x1216, 0x1232, 0x1233) and for any unknown id; TI: TISCI lists those ids as RESERVED and does not say what the firmware replies to one; for unknown ids not established in this pass; check: from Linux or U-Boot on the EVM send a header-only message of type 0x1100 with the ACK-on-processed flag (a patched ti_sci driver): a reply with the ACK bit clear means the model is right, a timeout means the firmware drops such a request */
    ti_dmsc_nak(client, &hdr, "no handler");
}

/* The outputs after the clock table's reset, outside the hold phase. */
static void ti_dmsc_reset_exit(Object *obj, ResetType type)
{
    TIDmscState *s = TI_DMSC(obj);

    if (s->clk_map) {
        ti_dmsc_clk_engine_eval(s);
        if (s->spl_clocks && ti_dmsc_clk_engine_on(s)) {
            ti_dmsc_clk_engine_spl(s);
        }
        ti_dmsc_clk_outs_update(s, true);
    }
}

static void ti_dmsc_fwl_reset(TIDmscState *s);
static void ti_dmsc_fwl_rm_grants(TIDmscState *s, bool main_only);
static void ti_dmsc_fwl_notify(TIDmscState *s, int fwl);
static void ti_dmsc_fwl_apply_boot(TIDmscState *s, bool main_only,
                                   bool msmc_only);

static void ti_dmsc_reset_hold(Object *obj, ResetType type)
{
    TIDmscState *s = TI_DMSC(obj);

    ti_dmsc_delayed_drop_all(s);
    qemu_mutex_lock(&s->lock);
    ti_dmsc_init_device_states(s);
    s->msmc_cache_size = s->soc_data->msmc_cache_default;
    ti_dmsc_fwl_reset(s);    /* proc_acl: sec_bcfg_defaults() (ti-dmsc-otp.c) */
    s->trace_dst_enables = 0;
    s->trace_src_enables = 0;
    s->psil_reg_count = 0;
    s->flow_dlg_count = 0;
    ti_dmsc_otp_reset(s);
    s->rm_bcfg_in = s->rm_bcfg_standin;
    for (uint32_t i = 0; i < s->num_clients; i++) {
        ti_dmsc_client_clear(&s->clients[i]);
    }
    /*
     * msg_handler contains realize-time function pointers, not guest state.
     * Clearing it during reset disables all TISCI handlers after the first
     * cold reset.
     */
    qemu_mutex_unlock(&s->lock);

    /*
     * Secure clients get a fresh boot notification after every reset.
     */
    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (s->clients[i].secure && !s->clients[i].no_boot_notification) {
            ti_dmsc_send_boot_notification(&s->clients[i]);
        }
    }
}

static TISciMsgHdr ti_dmsc_set_resp_flags(TISciMsgHdr *req_hdr, int add_flags)
{
    TISciMsgHdr resp = *req_hdr;
    resp.flags =
        ((req_hdr->flags & TISCI_MSG_FLAG_AOP) ? TISCI_MSG_FLAG_ACK : 0) |
        add_flags;
    return resp;
}

void ti_dmsc_answer(TIDmscClient *client, const TISciMsgHdr *hdr,
                    const char *nak_why)
{
    TISciMsgHdr resp = *hdr;

    if (nak_why) {
        ti_dmsc_nak(client, hdr, nak_why);
        return;
    }
    resp = ti_dmsc_set_resp_flags(&resp, 0);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

void ti_dmsc_answer_msg(TIDmscClient *client, void *msg, size_t nbytes)
{
    TISciMsgHdr *hdr = msg;

    *hdr = ti_dmsc_set_resp_flags(hdr, 0);
    if (!ti_dmsc_client_respond(client, msg, nbytes)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push 0x%x response into "
                      "sec-proxy thread=%u\n",
                      hdr->type, client->tx_thread_id);
    }
}

static void ti_dmsc_respond_hdr(TIDmscClient *client, TISciMsgHdr *hdr,
                                const char *what)
{
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push %s response into "
                      "sec-proxy thread=%u\n",
                      what, client->tx_thread_id);
    }
}

/*
 * TISCI devices and the PSCs (J784S4; TISCI 12.02.03 pm/devices.html,
 * TRM SPRUJ52E 5.2.2): each host's SET_DEVICE state is kept apart and
 * a device's programmed state is the highest of them (ON over RETENTION
 * over AUTO_OFF: "multiple processing entities can share a specific
 * hardware block"); MSG_FLAG_DEVICE_EXCLUSIVE claims it for one host.
 * The device's LPSCs (TRM Tables 5-11 to 5-13, ti-dmsc-j784s4-psc.c)
 * follow every device on them, as the SET_DEVICE_RESETS table of the
 * TISCI page gives the module state: ON is Enable (SyncReset with the
 * module reset, bit 1), RETENTION Disable (SwRstDisable with it),
 * AUTO_OFF SwRstDisable; LRSTZ is cleared while a device asserts its
 * local reset (bit 0), RESETISO set while one asked for
 * MSG_FLAG_DEVICE_RESET_ISO. A domain the TRM says "can be disabled"
 * goes off when none of its LPSCs is out of SwRstDisable. The current
 * state GET_DEVICE gives is read back from the PSC (ON while every LPSC
 * of the device is out of SwRstDisable in a domain that is on), so a
 * PSC written by TI's R5 SPL shows too. The LPSC of an A72 core (with
 * its RTI, TRM Table 5-11) follows the core: Enable while the core runs,
 * SwRstDisable once it has stopped (ti_dmsc_psc_follow_core()). An LPSC
 * that software outside TISCI left on (the boot hold) stays on through
 * the TISCI puts of the devices on it (ti_dmsc_psc_hold_scan()).
 */
#define TI_DMSC_PSC_SWRSTDISABLE 0
#define TI_DMSC_PSC_SYNCRESET    1
#define TI_DMSC_PSC_DISABLE      2
#define TI_DMSC_PSC_ENABLE       3

static size_t ti_dmsc_dev_hosts(const TIDmscState *s)
{
    return s->soc_data->num_hosts + 1;
}

static size_t ti_dmsc_host_slot(const TIDmscState *s, uint8_t host)
{
    const TIDmscHost *h = ti_dmsc_soc_host(s->soc_data, host);

    return h ? (size_t)(h - s->soc_data->hosts) : s->soc_data->num_hosts;
}

static uint8_t *ti_dmsc_dev_host(TIDmscState *s, uint16_t id, size_t slot)
{
    return &s->dev_host_state[id * ti_dmsc_dev_hosts(s) + slot];
}

/* The highest state any host holds the device in */
static uint8_t ti_dmsc_dev_combined(TIDmscState *s, uint16_t id)
{
    uint8_t st = TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF;

    for (size_t h = 0; h < ti_dmsc_dev_hosts(s); h++) {
        st = MAX(st, *ti_dmsc_dev_host(s, id, h));
    }
    return st;
}

/*
 * MCU R5FSS0 core 0 as a CPU of the machine ("mcu-r5f0-cpu"): the ROM
 * started it, so its device is ON from the start, held by the boot host
 * (the client that gets the BOOT_NOTIFICATION, MCU_0_R5_1 on the
 * J784S4); a put from that host (TI U-Boot's R5 SPL shutdown,
 * release_resources_for_core_shutdown()) turns it off and stops the
 * core. ti_dmsc_r5_reset() set the processor's own state.
 */
static void ti_dmsc_r5_mcu0_boot_state(TIDmscState *s)
{
    uint8_t host = 0;
    uint16_t dev;

    if (!s->r5_mcu0_cpu || !s->r5_table || !s->r5_cpus ||
        !s->soc_data->devices) {
        return;
    }
    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (s->clients[i].secure && !s->clients[i].no_boot_notification &&
            s->clients[i].host) {
            host = s->clients[i].host;
            break;
        }
    }
    dev = s->r5_table->r5s[0].dev_id;
    *ti_dmsc_dev_host(s, dev, ti_dmsc_host_slot(s, host)) =
        TISCI_MSG_VALUE_DEVICE_SW_STATE_ON;
    s->dev_prog_state[dev] = TISCI_MSG_VALUE_DEVICE_SW_STATE_ON;
    s->dev_hw_state[dev] = TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
}

/* The first entry of a device in the sorted table, or NULL */
static const TIDmscPscDev *ti_dmsc_psc_dev(TIDmscState *s, uint16_t id)
{
    size_t lo = 0, hi = s->num_psc_devs;

    while (lo < hi) {
        size_t mid = (lo + hi) / 2;

        if (s->psc_devs[mid].dev < id) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < s->num_psc_devs && s->psc_devs[lo].dev == id ?
           &s->psc_devs[lo] : NULL;
}

/* 1: the device has LPSCs the DMSC drives; cached, see psc_driven */
static bool ti_dmsc_psc_driven(TIDmscState *s, uint16_t id)
{
    if (!s->psc_devs || id >= s->soc_data->dev_id_limit) {
        return false;
    }
    if (!s->psc_driven) {
        s->psc_driven = g_new0(uint8_t, s->soc_data->dev_id_limit);
        for (size_t i = 0; i < s->num_psc_devs; i++) {
            const TIDmscPscDev *e = &s->psc_devs[i];
            bool ok = s->psc[e->psc];

            if (e->dev >= s->soc_data->dev_id_limit) {
                continue;
            }
            if (!s->psc_driven[e->dev]) {
                s->psc_driven[e->dev] = ok ? 1 : 2;
            } else if (!ok) {
                s->psc_driven[e->dev] = 2;
            }
        }
    }
    return s->psc_driven[id] == 1;
}

/* The device's current state, read back from its LPSCs */
/* HW-VERIFY(tisci): GET_DEVICE current_state is ON while every LPSC of the device is out of SwRstDisable in a domain that is on (so also in Disable/RETENTION and SyncReset), else OFF; the transitional value 2 is never returned; TI: pm/devices GET_DEVICE current_state "The actual state of the hardware"; which module states count as on is not said; check: SET_DEVICE TIMER8 (105) RETENTION then GET_DEVICE (0x0201): current_state 1 (ON) means the model is right, 0 means only Enable counts */
static uint8_t ti_dmsc_dev_current(TIDmscState *s, uint16_t id)
{
    const TIDmscPscDev *e;

    if (!s->soc_data->devices || !ti_dmsc_psc_driven(s, id)) {
        return s->dev_hw_state[id];
    }
    for (e = ti_dmsc_psc_dev(s, id);
         e < s->psc_devs + s->num_psc_devs && e->dev == id; e++) {
        TIK3PscState *p = s->psc[e->psc];

        if (!ti_k3_psc_domain_on(p, ti_k3_psc_lpsc_domain(p, e->lpsc)) ||
            ti_k3_psc_module_state(p, e->lpsc) ==
            TI_DMSC_PSC_SWRSTDISABLE) {
            return TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF;
        }
    }
    return TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
}

/*
 * ti-dmsc-proc.c: a MAIN R5F core is powered while every LPSC of its
 * device is in Enable, whoever wrote the PSC: the level of the PSC's
 * "lpsc-on", whose edges power the core on and off. The domain is not
 * looked at: the PSC model lets an LPSC reach Enable in a domain that is
 * off (its clk mark), and the A72 cores follow "lpsc-on" alone.
 * -1: the device's LPSCs are not driven here (no PSC, or kept).
 */
int ti_dmsc_dev_psc_enabled(TIDmscState *s, uint16_t id)
{
    const TIDmscPscDev *e;

    if (!s->soc_data->devices || !ti_dmsc_psc_driven(s, id)) {
        return -1;
    }
    for (e = ti_dmsc_psc_dev(s, id);
         e < s->psc_devs + s->num_psc_devs && e->dev == id; e++) {
        if ((ti_k3_psc_module_state(s->psc[e->psc], e->lpsc) & 0x1f) !=
            TI_DMSC_PSC_ENABLE) {
            return 0;
        }
    }
    return 1;
}

/* The module state a device asks of its LPSCs (TISCI SET_DEVICE) */
static unsigned ti_dmsc_psc_dev_ask(TIDmscState *s, uint16_t dev)
{
    /* TIFS holds an MCU R5F's LPSC off (SET_CTRL R5_LPSC = 0) */
    uint8_t st = ti_dmsc_r5_lpsc_off(s, dev) ?
                 TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF :
                 s->dev_prog_state[dev];
    bool mrst = s->dev_resets[dev] & 2;

    /* HW-VERIFY(tisci): SET_DEVICE maps to the PSC as: ON = LPSC Enable (SyncReset while the module reset, resets bit 1, is asserted), RETENTION = Disable (SwRstDisable with the module reset), AUTO_OFF = SwRstDisable; MDCTL.LRSTZ is cleared while resets bit 0 is asserted; an LPSC shared by several devices takes the highest state asked; TI: pm/devices SET_DEVICE and the SET_DEVICE_RESETS table give the module states for ON with resets; RETENTION = Disable and the sharing rule are readings (the firmware's PSC code is not public); check: SET_DEVICE (0x0200) TIMER8 (105) RETENTION (state 1) from host 12 with TIMER8 unused, read MDSTAT_11 0x0040082C: low 6 bits 2 means the model is right; ON with SET_DEVICE_RESETS (0x0202) resets = 2: expect STATE 1; resets = 1: bit 8 of MDCTL_11 0x00400A2C clear */
    return st == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON ?
           (mrst ? TI_DMSC_PSC_SYNCRESET : TI_DMSC_PSC_ENABLE) :
           st == TISCI_MSG_VALUE_DEVICE_SW_STATE_RETENTION && !mrst ?
           TI_DMSC_PSC_DISABLE : TI_DMSC_PSC_SWRSTDISABLE;
}

/*
 * One LPSC to what every device on it asks, with two more holders:
 *  - the A72 core whose LPSC it is (RTIn shares A72 core n's, TRM
 *    SPRUJ52E Table 5-11): Enable while the core runs, SwRstDisable once
 *    it has stopped, as it is while a put waits for the core's WFI
 *    (ti_dmsc_core_lpsc_want()); its RTI's request counts only while the
 *    core runs, so an RTI set ON before its core starts reads on once the
 *    core runs and the core's start is never the RTI's doing;
 *  - the boot hold (ti_dmsc_psc_hold_scan()).
 * MDCTL.LRSTZ is written for a device's request only: released while a
 * device asks the LPSC on (TISCI's SET_DEVICE_RESETS bit 0 clear),
 * cleared while any device on it asserts its local reset, and left as it
 * is when nothing but a core or the boot hold keeps it on (0 from reset,
 * as TI's R5 SPL leaves LPSC 80 for the running A72 core 0, ti-k3-psc.c).
 */
/* HW-VERIFY(psc): an A72 core's LPSC (PSC0 80, 81, 108, 109, 84, 85, 110, 111) is in Enable while the core runs and goes to SwRstDisable (its PD off) once a put of the core's device (PSCI CPU_OFF) has stopped it, even while RTIn, which shares the LPSC, is set ON; an RTI set ON while its core is off leaves the LPSC off until the core is started; MDCTL.LRSTZ stays 0 for a core's own start; TI: TRM SPRUJ52E 5.2.2 Table 5-11 (RTIn in A72 core n's LPSC), silent on how the firmware shares a core's LPSC with an RTI and on LRSTZ for the A72; check: on the EVM under Linux, bind rti_wdt to RTI1 (0x2210000), echo 0 > /sys/devices/system/cpu/cpu1/online, read PSC0 MDSTAT_81 0x00400944: STATE 0 means the model is right, 3 means the RTI holds it; echo 1 > .../cpu1/online and read MDCTL_81 0x00400B44 bit 8 with devmem2: 0 */
static void ti_dmsc_psc_update_lpsc(TIDmscState *s, uint8_t psc,
                                    uint8_t lpsc)
{
    TIK3PscState *p = s->psc[psc];
    unsigned next = TI_DMSC_PSC_SWRSTDISABLE, pd;
    bool lrst = false, iso = false, held = false, asked = false, lrstz;
    int core = -1;

    ti_dmsc_psc_sync(s);
    for (size_t i = 0; i < s->num_psc_devs; i++) {
        const TIDmscPscDev *e = &s->psc_devs[i];
        int c;

        if (e->psc != psc || e->lpsc != lpsc) {
            continue;
        }
        lrst |= s->dev_resets[e->dev] & 1;
        iso |= s->dev_flags[e->dev] & TISCI_MSG_FLAG_DEVICE_RESET_ISO;
        c = ti_dmsc_core_by_dev(s, e->dev);
        if (c >= 0) {
            core = c;
            continue;
        }
        if (!ti_dmsc_r5_lpsc_off(s, e->dev) &&
            s->dev_prog_state[e->dev] !=
            TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
            /* a held device keeps its domain on (RETENTION with MRST too) */
            held = asked = true;
        }
        next = MAX(next, ti_dmsc_psc_dev_ask(s, e->dev));
    }
    if (core >= 0) {
        int want = ti_dmsc_core_lpsc_want(s, core);

        if (want < 0) {
            next = ti_k3_psc_module_state(p, lpsc) & 0x1f;
            held = true;
        } else {
            next = want ? TI_DMSC_PSC_ENABLE : TI_DMSC_PSC_SWRSTDISABLE;
            held = want;
            asked &= want;
        }
    }
    if (s->psc_hold[psc][lpsc]) {
        next = MAX(next, s->psc_hold[psc][lpsc]);
        held = true;
    }
    /*
     * LPSC 0 of WKUP_PSC0 (0) and PSC0 (2), LPSC_wkup_alwayson and
     * LPSC_main_alwayson (TRM SPRUJ52E Tables 5-13, 5-11, on domain 0,
     * "PD can be disabled: No"), stays in Enable whatever its devices.
     */
    if (lpsc == 0 && psc != 1) {
        next = MAX(next, TI_DMSC_PSC_ENABLE);
    }
    lrstz = (asked || ti_k3_psc_module_lrstz(p, lpsc)) && !lrst;
    /* a core's LPSC nobody holds: LRSTZ back to 0 for the next start */
    if (core >= 0 && next == TI_DMSC_PSC_SWRSTDISABLE && !asked) {
        lrstz = false;
    }
    s->psc_busy = true;
    ti_k3_psc_set_module(p, lpsc, next, lrstz, iso);
    pd = ti_k3_psc_lpsc_domain(p, lpsc);
    if (!held && (s->psc_pd_off[psc] & (1ull << pd))) {
        bool used = false;

        for (unsigned m = 0; m < ti_k3_psc_num_lpsc(p); m++) {
            used |= ti_k3_psc_lpsc_domain(p, m) == pd &&
                    ti_k3_psc_module_state(p, m) != TI_DMSC_PSC_SWRSTDISABLE;
        }
        /* HW-VERIFY(tisci): the firmware switches a power domain off (PDSTAT.STATE 0) as soon as its last LPSC is in SwRstDisable and no device on it is held, for the domains the TRM says can be disabled; TI: TRM SPRUJ52E Tables 5-11 to 5-13 "PD can be disabled"; when the firmware does it is not said (pm/devices describes devices, not domains); check: for a domain with one device (e.g. the PD of LPSC 80-81 or a peripheral with its own PD per Table 5-11): SET_DEVICE ON, read PDSTAT_n (0x00400200 + 4n) bit 0 = 1, SET_DEVICE AUTO_OFF, read again: 0 means the model is right */
        if (!used) {
            ti_k3_psc_set_domain(p, pd, false);
        }
    }
    s->psc_busy = false;
    trace_dmsc_psc_lpsc(psc, lpsc, next, lrstz, iso);
}

/*
 * The boot hold. An LPSC that software outside TISCI leaves out of
 * SwRstDisable with no TISCI device asking for that state holds it, as
 * if the devices that software powered (the R5 SPL's console UART8,
 * GTC0, the DDR, OSPI0, ...) had been set ON by a host that never puts
 * them: the start state of a direct boot (ti-j784s4.c, "on-lpsc"), the
 * LPSCs TI's ROM leaves on ("rom-lpscs") and every later register write
 * (TI's R5 SPL, TI's SBL), taken after each GO a register write makes.
 * A TISCI put of a sibling (UART4-7/9 on LPSC 45, GPIO2/4/6 or an
 * interrupt router on LPSC 9, A72SS0 on 78) leaves such an LPSC on; a
 * register write that lowers it lowers the hold with it. The devices'
 * programmed states stay AUTO_OFF (no host asked; their clocks in AUTO
 * are not enabled, ti_dmsc_clk_enabled()). Not held: LPSC 0 (always on
 * anyway) and the LPSCs of processors (A72, R5F, C7x), which follow
 * their core or their TISCI device.
 */
/* HW-VERIFY(psc): an LPSC the boot flow (TI's ROM, TI's R5 SPL or SBL with direct PSC writes) leaves on stays on when a TISCI device on it is put, until a PSC register write lowers it; the devices on it keep programmed state AUTO_OFF (no host holds them) while GET_DEVICE reads them ON; TI: silent (TISCI pm/devices describes per-device states only; how the firmware adopts at hand-over an LPSC it did not turn on is not said, its PM source is not public); check: on the EVM at the Linux prompt (console on UART8, PSC0 LPSC 45), put UART4 (391, LPSC 45) ON then AUTO_OFF with k3conf set device (TISCI states ON 2 and AUTO_OFF 0; check k3conf's help for its own encoding first), then read PSC0 MDSTAT_45 0x004008B4 with devmem2: STATE 3 and the console alive means the model is right; k3conf dump device 395 shows UART8's programmed and current state */
static void ti_dmsc_psc_hold_scan(TIDmscState *s)
{
    uint8_t ask[3][TI_K3_PSC_MAX_LPSC] = { 0 };
    DECLARE_BITMAP(proc, 3 * TI_K3_PSC_MAX_LPSC) = { 0 };

    for (size_t i = 0; i < s->num_psc_devs; i++) {
        const TIDmscPscDev *e = &s->psc_devs[i];

        if (e->dev >= s->soc_data->dev_id_limit || e->psc >= 3 ||
            e->lpsc >= TI_K3_PSC_MAX_LPSC || !s->psc[e->psc]) {
            continue;
        }
        if (ti_dmsc_dev_is_proc(s, e->dev)) {
            set_bit(e->psc * TI_K3_PSC_MAX_LPSC + e->lpsc, proc);
        }
        ask[e->psc][e->lpsc] = MAX(ask[e->psc][e->lpsc],
                                   ti_dmsc_psc_dev_ask(s, e->dev));
    }
    for (int psc = 0; psc < 3; psc++) {
        TIK3PscState *p = s->psc[psc];

        for (unsigned m = 0; p && m < ti_k3_psc_num_lpsc(p) &&
             m < TI_K3_PSC_MAX_LPSC; m++) {
            uint8_t *h = &s->psc_hold[psc][m];
            unsigned st = ti_k3_psc_module_state(p, m) & 0x1f;

            if (test_bit(psc * TI_K3_PSC_MAX_LPSC + m, proc) ||
                (m == 0 && psc != 1) || st == TI_DMSC_PSC_SWRSTDISABLE ||
                st > TI_DMSC_PSC_ENABLE) {
                *h = 0;
            } else if (st < *h || ask[psc][m] < st) {
                /* lowered by a register write, or on with nobody asking */
                *h = st;
            }
        }
    }
}

/*
 * After any PSC change, the DMSC's or a register write (TI's R5 SPL): a
 * device whose LPSC left the on states lost its context
 * (context_loss_count, TISCI pm/devices.html GET_DEVICE).
 *
 * Not while the DMSC is in reset: a PSC write then (QEMU's -device loader
 * writes PSC0 in the machine reset's hold phase, before the SoC's units
 * hold theirs) would sync the PSCs to the cores the reset is stopping,
 * i.e. put an A72 core's LPSC the write just enabled back to SwRstDisable,
 * and the PSC's own hold phase would then lower its "lpsc-on" for good
 * (ti-j784s4.c ti_j784s4_a72_lpsc()). The reset clears the counts and the
 * sync anyway (ti_dmsc_reset_hold()); the first PSC use after it takes
 * the PSCs as the reset left them (ti_dmsc_psc_sync()).
 */
static void ti_dmsc_psc_changed(void *opaque)
{
    TIDmscState *s = opaque;

    if (s->psc_busy || !s->soc_data || !s->soc_data->devices ||
        !s->dev_was_on || !s->psc_devs ||
        resettable_is_in_reset(OBJECT(s))) {
        return;
    }
    ti_dmsc_psc_sync(s);
    ti_dmsc_psc_hold_scan(s);
    for (size_t i = 0; i < s->num_psc_devs; i++) {
        uint16_t id = s->psc_devs[i].dev;
        bool on;

        if (i && s->psc_devs[i - 1].dev == id) {
            continue;
        }
        if (!ti_dmsc_psc_driven(s, id)) {
            continue;
        }
        on = ti_dmsc_dev_current(s, id) == TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
        /* HW-VERIFY(tisci): GET_DEVICE context_loss_count goes up by one each time a device's LPSCs leave the on states (an ON to AUTO_OFF change, a PSC register write, a MAIN reset) and is 0 at start; TI: pm/devices GET_DEVICE: "how many times the device has lost context"; when it counts is not said (a reading); TI Linux reads it and no driver here uses it; check: GET_DEVICE (0x0201) of an unused device (TIMER8 = 105), SET_DEVICE (0x0200) ON, AUTO_OFF, ON, GET_DEVICE again: the count one higher means the model is right; unchanged means it counts something else (e.g. only a power-domain loss) */
        if (s->dev_was_on[id] && !on) {
            s->dev_ctx_loss[id]++;
        }
        s->dev_was_on[id] = on;
    }
    ti_dmsc_c7x_psc_sync(s);            /* a C7x core follows its LPSC */
}

/* @core's LPSC to what the core asks (ti_dmsc_core_lpsc_want()) */
void ti_dmsc_psc_follow_core(TIDmscState *s, int core)
{
    const TIDmscPscDev *e;
    bool changed = false;
    uint16_t dev;
    int want;

    if (!s->psc_devs || !s->soc_data->devices || !s->core_table ||
        s->psc_busy || core < 0 || core >= s->core_table->num_cores) {
        return;
    }
    ti_dmsc_psc_sync(s);
    want = ti_dmsc_core_lpsc_want(s, core);
    dev = s->core_table->cores[core].dev_id;
    for (e = ti_dmsc_psc_dev(s, dev);
         want >= 0 && e && e < s->psc_devs + s->num_psc_devs && e->dev == dev;
         e++) {
        TIK3PscState *p = s->psc[e->psc];
        bool on;

        if (!p) {
            continue;
        }
        on = (ti_k3_psc_module_state(p, e->lpsc) & 0x1f) ==
             TI_DMSC_PSC_ENABLE &&
             ti_k3_psc_domain_on(p, ti_k3_psc_lpsc_domain(p, e->lpsc));
        if (on != want) {
            ti_dmsc_psc_update_lpsc(s, e->psc, e->lpsc);
            changed = true;
        }
    }
    if (changed) {
        ti_dmsc_psc_changed(s);
    }
}

/*
 * The first PSC use after a reset (the PSCs then hold their reset state,
 * the boot flow's start state included, whichever of the DMSC and the
 * PSCs QEMU reset first): the boot hold taken, the A72 cores' LPSCs
 * brought to their cores (A72 core 0 runs from reset on a machine
 * without the MCU R5F), and each device's "was on" taken from the PSCs,
 * so that its first loss is counted.
 */
static void ti_dmsc_psc_sync(TIDmscState *s)
{
    if (s->psc_synced || !s->psc_devs || !s->soc_data->devices ||
        !s->dev_was_on) {
        return;
    }
    s->psc_synced = true;
    memset(s->psc_hold, 0, sizeof(s->psc_hold));
    ti_dmsc_psc_hold_scan(s);
    for (size_t i = 0; s->core_table && i < s->core_table->num_cores; i++) {
        ti_dmsc_psc_follow_core(s, i);
    }
    for (size_t i = 0; i < s->num_psc_devs; i++) {
        uint16_t id = s->psc_devs[i].dev;

        if (ti_dmsc_psc_driven(s, id)) {
            s->dev_was_on[id] = ti_dmsc_dev_current(s, id) ==
                                TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
        }
    }
}

/* The PSC's refresh hook: a core QEMU's PSCI started or stopped */
static void ti_dmsc_psc_refresh(void *opaque)
{
    TIDmscState *s = opaque;

    if (s->psc_busy || !s->core_table || !s->psc_devs ||
        resettable_is_in_reset(OBJECT(s))) {
        return;
    }
    for (size_t i = 0; i < s->core_table->num_cores; i++) {
        ti_dmsc_psc_follow_core(s, i);
    }
}

bool ti_dmsc_psc_driving(TIDmscState *s)
{
    return s->psc_busy;
}

/* A device's programmed state, resets or flags changed: its LPSCs follow */
static void ti_dmsc_psc_update_dev(TIDmscState *s, uint16_t id)
{
    const TIDmscPscDev *e;

    if (!ti_dmsc_psc_driven(s, id)) {
        return;
    }
    for (e = ti_dmsc_psc_dev(s, id);
         e < s->psc_devs + s->num_psc_devs && e->dev == id; e++) {
        ti_dmsc_psc_update_lpsc(s, e->psc, e->lpsc);
    }
    ti_dmsc_psc_changed(s);
}

/* HW-VERIFY(tisci): each TISCI device drives the LPSCs of the TRM rows matched to it by name (324 devices; the aliases where TISCI and TRM names differ are readings), with A72SS0 on PSC0 LPSC 78 where the TRM's rows 78/79 contradict their LPSC names; 89 devices have no LPSC; TI: TRM SPRUJ52E 5.2.2 Tables 5-11 to 5-13 (modules per LPSC) and TISCI devices (ids); no TI table ties device id to LPSC except TI U-Boot r5/j784s4/dev-data.c for its 34 devices, which agree; check: for a device of interest dump md.l 0x00400800 0x80 (PSC0 MDSTAT), md.l 0x00420800 0x1b (BOLTON) and md.l 0x42000800 0x16 (WKUP) before and after SET_DEVICE ON: the words that change are the device's LPSCs; compare with hw/misc/ti-dmsc-j784s4-psc.c */
/* ti-dmsc-proc.c: SET_CTRL R5_LPSC changed what holds the device's LPSC */
void ti_dmsc_dev_refresh(TIDmscState *s, uint16_t id)
{
    if (!ti_dmsc_psc_driven(s, id)) {
        s->dev_hw_state[id] =
            s->dev_prog_state[id] == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF ||
            ti_dmsc_r5_lpsc_off(s, id) ?
            TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF :
            TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
        return;
    }
    ti_dmsc_psc_update_dev(s, id);
}

void ti_dmsc_set_pscs(TIDmscState *s, TIK3PscState *const psc[3],
                      const TIDmscPscDev *devs, size_t num_devs,
                      const uint64_t pd_off[3])
{
    for (int i = 0; i < 3; i++) {
        s->psc[i] = psc[i];
        if (psc[i]) {
            ti_k3_psc_set_notify(psc[i], ti_dmsc_psc_changed, s);
            ti_k3_psc_set_refresh(psc[i], ti_dmsc_psc_refresh, s);
        }
    }
    s->psc_devs = devs;
    s->num_psc_devs = num_devs;
    s->psc_pd_off = pd_off;
}

static void ti_dmsc_handle_set_clock(TIDmscClient *client, TISciMsgHdr *hdr,
                                     uint16_t thread_id, const uint32_t *words,
                                     size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgSetClockReq *req = (struct TisciMsgSetClockReq *)words;
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);
    int idx;

    trace_dmsc_handle_set_clock(ti_dmsc_message_name_from_id(hdr->type),
                                ti_dmsc_host_name(s, hdr->host), req->device,
                                ti_dmsc_dev_name(s, req->device), clk,
                                req->state);

    if (s->soc_data->clocks) {
        idx = ti_dmsc_clock_find(s, "SET_CLOCK", req->device, clk);
        if (idx < 0 || req->state > TISCI_MSG_VALUE_CLOCK_SW_STATE_REQ) {
            ti_dmsc_nak(client, hdr, "no such clock or state");
            return;
        }
        s->clk_state[idx] = req->state;
        /* "Allow this clock's frequency to be changed while it is running" */
        s->clk_allow[idx] = !!(hdr->flags &
                               TISCI_MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE);
    }
    ti_dmsc_respond_hdr(client, hdr, "SET_CLOCK");
}

/*
 * SET_CLOCK_PARENT: the AM64x stores no clock tree state and only ACKs. A
 * SoC with a clock table switches a mux to one of its parents.
 */
static void ti_dmsc_handle_set_clock_parent(TIDmscClient *client,
                                            TISciMsgHdr *hdr,
                                            uint16_t thread_id,
                                            const uint32_t *words,
                                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgSetClockParentReq *req =
        (struct TisciMsgSetClockParentReq *)words;
    uint32_t clk = ti_dmsc_clk_id(req->clk_id, req->clk_id32);
    uint32_t parent = ti_dmsc_clk_id(req->parent_id, req->parent_id32);
    int idx, pidx;

    trace_dmsc_handle_set_clock_parent(ti_dmsc_message_name_from_id(hdr->type),
                                       ti_dmsc_host_name(s, hdr->host),
                                       req->dev_id,
                                       ti_dmsc_dev_name(s, req->dev_id),
                                       clk, parent);

    if (s->soc_data->clocks) {
        idx = ti_dmsc_clock_find(s, "SET_CLOCK_PARENT", req->dev_id, clk);
        if (idx < 0 || !ti_dmsc_soc_clock_has_parent(s->soc_data, idx,
                                                     parent)) {
            ti_dmsc_nak(client, hdr, "no such mux or parent");
            return;
        }
        /*
         * pm/clocks.html SET_CLOCK_PARENT: "The clock must be disabled
         * (TISCI_MSG_VALUE_CLOCK_SW_STATE_UNREQ) for this message to
         * succeed". Refused here only while a host REQuests it: a clock
         * in AUTO (the reset state) is taken, as TI's Linux sets
         * assigned-clock-parents with the device's power domain on and
         * the clock in AUTO (sci-clk.c, of_clk_set_defaults() after the
         * genpd attach), which works on silicon (reading).
         */
        /* HW-VERIFY(tisci): SET_CLOCK_PARENT (0x0102) is NAKed only while the clock's requested state is REQ; a clock in AUTO (the start state) is reparented even with its device on; TI: pm/clocks SET_CLOCK_PARENT: "The clock must be disabled (TISCI_MSG_VALUE_CLOCK_SW_STATE_UNREQ) for this message to succeed"; TI Linux and U-Boot apply assigned-clock-parents with the device on and the clock in AUTO and work on silicon (reading); check: on a mux of an unused device (MCAN0 = 245 clk 1): SET_CLOCK (0x0100) state AUTO (1) with the device ON, SET_CLOCK_PARENT to parent 5: the model ACKs; then SET_CLOCK state REQ (2) and SET_CLOCK_PARENT again: the model NAKs */
        if (s->clk_state[idx] == TISCI_MSG_VALUE_CLOCK_SW_STATE_REQ) {
            ti_dmsc_nak(client, hdr, "clock requested (not UNREQ)");
            return;
        }
        pidx = ti_dmsc_soc_clock_index(s->soc_data, req->dev_id, parent);
        s->clk_parent[idx] = parent;
        s->clk_rate[idx] = s->clk_rate[pidx];
        ti_dmsc_clk_changed(s, idx);
        ti_dmsc_clksel_reflect(s, idx);
        ti_dmsc_clk_engine_parent(s, idx);
    }
    ti_dmsc_respond_hdr(client, hdr, "SET_CLOCK_PARENT");
}

/*
 * After a SET_FREQ of clock @idx: if it is a clock output of the SoC
 * pseudo-device (a clock the board feeds the SoC), the request told the
 * firmware that clock's rate (TISCI pm/clocks.html SET_FREQ: "Calling set
 * frequency on a clock input to the SoC pseudo-device will inform the
 * Power Manager Micro Controller (PMMC) of that clock's frequency. Setting
 * a frequency of zero will indicate the clock is disabled"; TI's PM code,
 * TF-A v2.16 ti_device_clk.c: the device's OUTPUT clocks take the value).
 * Every mux parent option that is this board clock now has the rate, and
 * so has a mux that selects it.
 * HW-VERIFY(clk): SET_FREQ of a BOARD0 clock output (e.g. 157/99 EXT_REFCLK1_OUT) sets the rate GET_FREQ gives for every parent option named after it; TI: pm/clocks SET_FREQ "will inform the PMMC of that clock's frequency", no word on GET_FREQ of the consumers; check: SET_FREQ 157/99 25 MHz, GET_FREQ 105/9 (TIMER8 parent EXT_REFCLK1)
 */
static void ti_dmsc_clk_board_rate(TIDmscState *s, int idx)
{
    const TIDmscSocData *soc = s->soc_data;
    const TIDmscClock *c = &soc->clocks[idx];
    bool any = false;

    if (!s->clk_map) {
        return;
    }
    for (size_t i = 0; i < s->clk_map->num_board; i++) {
        const TIDmscClkBoard *b = &s->clk_map->board[i];
        int p, user;

        if (b->board_dev != c->dev || b->board_clk != c->clk) {
            continue;
        }
        p = ti_dmsc_soc_clock_index(soc, b->dev, b->clk);
        if (p < 0) {
            continue;
        }
        s->clk_rate[p] = s->clk_rate[idx];
        user = ti_dmsc_clk_user(s, p);
        if (user >= 0 && user != p) {
            s->clk_rate[user] = s->clk_rate[idx];
            ti_dmsc_clk_changed(s, user);
        }
        any = true;
    }
    if (any) {
        trace_dmsc_clock_rate("BOARD", c->dev, c->clk, s->clk_rate[idx]);
        /* a PLL may run on it (TIDmscClkMap xref_shift) */
        ti_dmsc_clk_engine_eval(s);
    }
}

/*
 * SET_FREQ and QUERY_FREQ: the AM64x ACKs SET_FREQ and echoes the target
 * for QUERY_FREQ. A SoC with a clock table checks the request against the
 * clock (ti_dmsc_soc_pick_rate()); SET_FREQ stores the rate.
 */
static bool ti_dmsc_pick_freq(TIDmscClient *client, TISciMsgHdr *hdr,
                              const struct TisciMsgSetFreqReq *req,
                              int *idx, uint64_t *rate, TIDmscClkPick *pk)
{
    TIDmscState *s = client->dmsc;
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);

    trace_dmsc_handle_freq_req(ti_dmsc_message_name_from_id(hdr->type),
                               ti_dmsc_host_name(s, hdr->host), req->device,
                               ti_dmsc_dev_name(s, req->device), clk,
                               req->min_freq_hz, req->target_freq_hz,
                               req->max_freq_hz);

    *idx = ti_dmsc_clock_find(s, ti_dmsc_message_name_from_id(hdr->type),
                              req->device, clk);
    if (*idx < 0) {
        ti_dmsc_nak(client, hdr, "no such clock");
        return false;
    }
    pk->li = pk->plink = -1;
    if (ti_dmsc_clk_engine_on(s) &&
        (ti_dmsc_clk_engine_link(s, *idx) >= 0 ||
         ti_dmsc_clk_hsdiv_source(s, *idx) >= 0)) {
        if (!ti_dmsc_clk_engine_pick(s, *idx, req->min_freq_hz,
                                     req->target_freq_hz, req->max_freq_hz,
                                     rate, pk,
                                     ti_dmsc_clk_enabled(s, *idx) &&
                                     !s->clk_allow[*idx] &&
                                     !(hdr->flags &
                                       TISCI_MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE))) {
            ti_dmsc_nak(client, hdr, "rate out of range");
            return false;
        }
        return true;
    }
    if (!ti_dmsc_soc_pick_rate(&s->soc_data->clocks[*idx], s->clk_rate[*idx],
                               req->min_freq_hz, req->target_freq_hz,
                               req->max_freq_hz, rate)) {
        ti_dmsc_nak(client, hdr, "rate out of range");
        return false;
    }
    return true;
}

static void ti_dmsc_handle_set_freq(TIDmscClient *client, TISciMsgHdr *hdr,
                                    uint16_t thread_id, const uint32_t *words,
                                    size_t nwords)
{
    TIDmscState *s = client->dmsc;
    uint64_t rate;
    TIDmscClkPick pk;
    int idx;

    if (s->soc_data->clocks) {
        if (!ti_dmsc_pick_freq(client, hdr,
                               (const struct TisciMsgSetFreqReq *)words,
                               &idx, &rate, &pk)) {
            return;
        }
        if (pk.li >= 0 || pk.plink >= 0) {
            ti_dmsc_clk_engine_apply(s, &pk);
        }
        s->clk_rate[idx] = rate;
        ti_dmsc_clk_board_rate(s, idx);
        if (s->clk_map && s->clk_map->counter_hz &&
            s->soc_data->clocks[idx].dev == s->clk_map->counter_dev &&
            s->soc_data->clocks[idx].clk == s->clk_map->counter_clk &&
            rate != s->clk_map->counter_hz) {
            warn_report("ti-dmsc: SET_FREQ %u/%u to %" PRIu64 " Hz: the "
                        "counter it drives runs at %" PRIu64 " Hz and does "
                        "not follow", s->clk_map->counter_dev,
                        s->clk_map->counter_clk, rate,
                        s->clk_map->counter_hz);
        }
        trace_dmsc_clock_rate("SET_FREQ", s->soc_data->clocks[idx].dev,
                              s->soc_data->clocks[idx].clk, rate);
        ti_dmsc_clk_changed(s, idx);
    }
    ti_dmsc_respond_hdr(client, hdr, "SET_FREQ");
}

static void ti_dmsc_handle_query_freq(TIDmscClient *client, TISciMsgHdr *hdr,
                                      uint16_t thread_id, const uint32_t *words,
                                      size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgQueryFreqReq *req = (struct TisciMsgQueryFreqReq *)words;
    struct TisciMsgQueryFreqResp resp = {0};
    uint64_t rate = req->target_freq_hz;
    TIDmscClkPick pk;
    int idx;

    if (s->soc_data->clocks) {
        if (!ti_dmsc_pick_freq(client, hdr,
                               (const struct TisciMsgSetFreqReq *)words,
                               &idx, &rate, &pk)) {
            return;
        }
        trace_dmsc_clock_rate("QUERY_FREQ", s->soc_data->clocks[idx].dev,
                              s->soc_data->clocks[idx].clk, rate);
    } else {
        trace_dmsc_handle_query_freq(ti_dmsc_message_name_from_id(hdr->type),
                                     ti_dmsc_host_name(s, hdr->host),
                                     ti_dmsc_dev_name(s, req->device),
                                     req->clk, req->clk32,
                                     req->target_freq_hz);
    }

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.freq_hz = rate;

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push QUERY_FREQ response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_handle_get_freq(TIDmscClient *client, TISciMsgHdr *hdr,
                                    uint16_t thread_id, const uint32_t *words,
                                    size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgGetFreqReq *req = (struct TisciMsgGetFreqReq *)words;
    struct TisciMsgQueryFreqResp resp = {0};
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);
    int idx;

    trace_dmsc_handle_get_freq(ti_dmsc_message_name_from_id(hdr->type),
                               ti_dmsc_host_name(s, hdr->host), req->device,
                               ti_dmsc_dev_name(s, req->device), clk);

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    if (s->soc_data->clocks) {
        idx = ti_dmsc_clock_find(s, "GET_FREQ", req->device, clk);
        if (idx < 0) {
            ti_dmsc_nak(client, hdr, "no such clock");
            return;
        }
        /*
         * HW-VERIFY(tisci): GET_FREQ of a clock that is not enabled ACKs with its rate; TI: pm/clocks GET_FREQ "will only succeed if the clock is currently enabled, otherwise it returns nack", while TI's PM code (TF-A v2.16 drivers/ti/pd/ti_device_clk.c ti_device_clk_get_freq()) answers with no such check and TI Linux sci-clk.c l.141-157 asks for every clock; check: SET_DEVICE UART0 (146) off, GET_FREQ 146/0, see ACK or NAK
         */
        resp.freq_hz = s->clk_rate[idx];
        trace_dmsc_clock_rate("GET_FREQ", req->device, clk, resp.freq_hz);
    } else {
        /*
         * Clock rates are not modelled per device. Return the fixed 200 MHz
         * rate used by the AM64x board model for generic clocks.
         */
        resp.freq_hz = 200000000ULL;
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_FREQ response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_handle_get_clock_parents(TIDmscClient *client,
                                             TISciMsgHdr *hdr,
                                             uint16_t thread_id,
                                             const uint32_t *words,
                                             size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgGetNumClockParentsReq *req =
        (struct TisciMsgGetNumClockParentsReq *)words;
    struct TisciMsgGetNumClockParentsResp resp = {0};
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);
    int idx;

    trace_dmsc_handle_get_clock_parents(
        ti_dmsc_message_name_from_id(hdr->type),
        ti_dmsc_host_name(s, hdr->host), req->device,
        ti_dmsc_dev_name(s, req->device), clk);

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    if (s->soc_data->clocks) {
        uint32_t n;

        idx = ti_dmsc_clock_find(s, "GET_NUM_CLOCK_PARENTS", req->device,
                                 clk);
        if (idx < 0) {
            ti_dmsc_nak(client, hdr, "no such clock");
            return;
        }
        n = s->soc_data->clocks[idx].num_parents;
        /*
         * pm/clocks.html: num_parents32 holds the count when num_parents
         * is 255 and "will contain 0xFFFFFFFF otherwise" (Linux ti_sci.c
         * reads it only for 255).
         */
        resp.num_parents = MIN(n, TISCI_MSG_CLK_ID_EXT);
        resp.num_parents32 = n >= TISCI_MSG_CLK_ID_EXT ? n : UINT32_MAX;
        trace_dmsc_clock_rate("GET_NUM_CLOCK_PARENTS", req->device, clk, n);
    } else {
        /*
         * Clock parent topology is not modelled. Report two possible
         * parents, which is the minimum topology where SET_CLOCK_PARENT has
         * a meaning.
         */
        resp.num_parents = 2;
        resp.num_parents32 = UINT_MAX;
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_CLOCK_PARENTS response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * GET_CLOCK_PARENT: the AM64x reports parent 0 for all clocks. A SoC with a
 * clock table gives a mux's current parent and NAKs other clocks.
 */
static void ti_dmsc_handle_get_clock_parent(TIDmscClient *client,
                                            TISciMsgHdr *hdr,
                                            uint16_t thread_id,
                                            const uint32_t *words,
                                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgGetClockParentReq *req =
        (struct TisciMsgGetClockParentReq *)words;
    struct TisciMsgGetClockParentResp resp = {0};
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);
    int idx;

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.parent = 0;
    resp.parent32 = 0;

    if (s->soc_data->clocks) {
        idx = ti_dmsc_clock_find(s, "GET_CLOCK_PARENT", req->device, clk);
        if (idx < 0 || !(s->soc_data->clocks[idx].flags & TI_DMSC_CLK_MUX)) {
            ti_dmsc_nak(client, hdr, "no such mux");
            return;
        }
        /* parent32: the id when parent is 255, else 0xFFFFFFFF (as above) */
        resp.parent = MIN(s->clk_parent[idx], TISCI_MSG_CLK_ID_EXT);
        resp.parent32 = s->clk_parent[idx] >= TISCI_MSG_CLK_ID_EXT ?
                        s->clk_parent[idx] : UINT32_MAX;
        trace_dmsc_clock_rate("GET_CLOCK_PARENT", req->device, clk,
                              s->clk_parent[idx]);
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_CLOCK_PARENT response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * GET_CLOCK: Linux's sci-clk also sends it to clk + 1 .. clk + n of a mux
 * to find which parent ids exist; with a clock table only real ones ACK.
 */
static void ti_dmsc_handle_get_clock(TIDmscClient *client, TISciMsgHdr *hdr,
                                     uint16_t thread_id, const uint32_t *words,
                                     size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgGetClockReq *req = (struct TisciMsgGetClockReq *)words;
    struct TisciMsgGetClockResp resp = {0};
    uint32_t clk = ti_dmsc_clk_id(req->clk, req->clk32);
    int idx;

    trace_dmsc_handle_get_clock(ti_dmsc_message_name_from_id(hdr->type),
                                ti_dmsc_host_name(s, hdr->host), req->device,
                                ti_dmsc_dev_name(s, req->device), clk);

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    if (s->soc_data->clocks) {
        idx = ti_dmsc_clock_find(s, "GET_CLOCK", req->device, clk);
        if (idx < 0) {
            ti_dmsc_nak(client, hdr, "no such clock");
            return;
        }
        /*
         * Running (TISCI pm/clocks.html): REQ, or AUTO while its device
         * is on ("If the device is enabled, then the clock is enabled"),
         * and a rate other than 0 (a gated HSDIV, an unconnected input)
         */
        /* HW-VERIFY(tisci): GET_CLOCK (0x0101) current_state is READY when the clock is REQuested, or in AUTO with its device's current state ON, and its rate is not 0; else NOT_READY; TI: pm/clocks: "If the device is enabled, then the clock is enabled" for AUTO; what current_state reads for a clock whose source is off or absent is not said; check: GET_CLOCK dev 146 (UART0) clk 0 with UART0 off (model: NOT_READY) and after SET_DEVICE ON (model: READY); and for a clock on an unconnected board input (0 Hz in the model) with its device on */
        resp.programmed_state = s->clk_state[idx];
        resp.current_state =
            (s->clk_state[idx] == TISCI_MSG_VALUE_CLOCK_SW_STATE_REQ ||
             (s->clk_state[idx] == TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO &&
              ti_dmsc_dev_current(s, req->device) ==
              TISCI_MSG_VALUE_DEVICE_HW_STATE_ON)) && s->clk_rate[idx] ?
            TISCI_MSG_VALUE_CLOCK_HW_STATE_READY :
            TISCI_MSG_VALUE_CLOCK_HW_STATE_NOT_READY;
    } else {
        resp.current_state = resp.programmed_state =
            TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_CLOCK response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * Processor messages carry the processor id in their first byte. A SoC with
 * a processor table NAKs ids it doesn't list; the AM64x answers any id.
 */
static bool ti_dmsc_proc_check(TIDmscClient *client, TISciMsgHdr *hdr,
                               const uint32_t *words)
{
    TIDmscState *s = client->dmsc;
    uint8_t proc_id = ((const uint8_t *)words)[sizeof(TISciMsgHdr)];

    if (s->soc_data->procs && !ti_dmsc_soc_proc(s->soc_data, proc_id)) {
        trace_dmsc_proc_nak(ti_dmsc_message_name_from_id(hdr->type), proc_id);
        ti_dmsc_nak(client, hdr, "no such processor");
        return false;
    }
    return true;
}

/* A processor message for an id the SoC lists but has no core for. */
static void ti_dmsc_proc_unimp(TIDmscClient *client, TISciMsgHdr *hdr,
                               uint8_t proc_id)
{
    TIDmscState *s = client->dmsc;

    if (s->soc_data->procs) {
        ti_dmsc_proc_log_unimp(s, hdr->type,
                               ti_dmsc_message_name_from_id(hdr->type),
                               proc_id, ti_dmsc_proc_name(s, proc_id));
    }
}

/* The core of a processor message, -1 (logged) if none. */
static int ti_dmsc_proc_core(TIDmscClient *client, TISciMsgHdr *hdr,
                             uint8_t proc_id)
{
    int core = ti_dmsc_core_by_proc(client->dmsc, proc_id);

    if (core < 0 && ti_dmsc_r5_by_proc(client->dmsc, proc_id) < 0 &&
        ti_dmsc_c7x_by_proc(client->dmsc, proc_id) < 0) {
        ti_dmsc_proc_unimp(client, hdr, proc_id);
    }
    return core;
}

/* The R5 entry of a processor message without a core, -1 if none. */
static int ti_dmsc_proc_r5(TIDmscClient *client, int core, uint8_t proc_id)
{
    return core < 0 ? ti_dmsc_r5_by_proc(client->dmsc, proc_id) : -1;
}

/* The C7x of a processor message (ti-dmsc-proc.c), -1 if none. */
static int ti_dmsc_proc_c7x(TIDmscClient *client, uint8_t proc_id)
{
    return ti_dmsc_c7x_by_proc(client->dmsc, proc_id);
}

static void ti_dmsc_stop_proc(TIDmscClient *client, TISciMsgHdr *hdr,
                              uint16_t thread_id, const uint32_t *words,
                              size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TiSciMsgReqProcRelease *req = (struct TiSciMsgReqProcRelease *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);
    int core, r5, c7x;

    trace_dmsc_stop_proc(ti_dmsc_proc_name(client->dmsc, req->processor_id),
                         req->processor_id,
                         ti_dmsc_host_name(client->dmsc, hdr->host));

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    core = ti_dmsc_proc_core(client, hdr, req->processor_id);
    if (core >= 0 && !ti_dmsc_core_release(s, core, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    r5 = ti_dmsc_proc_r5(client, core, req->processor_id);
    if (r5 >= 0 && !ti_dmsc_r5_release(s, r5, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    c7x = ti_dmsc_proc_c7x(client, req->processor_id);
    if (c7x >= 0 && !ti_dmsc_c7x_release(s, c7x, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    if (s->soc_data->am64x_side_effects &&
        req->processor_id == SCICLIENT_PROCID_MCU_M4FSS0_C0) {
        s->m4_running = false;
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push PROC_RELEASE response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_start_proc(TIDmscClient *client, TISciMsgHdr *hdr,
                               uint16_t thread_id, const uint32_t *words,
                               size_t nwords)
{
    struct TiSciMsgReqProcRequest *req = (struct TiSciMsgReqProcRequest *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);
    int core, r5, c7x;

    trace_dmsc_start_proc(ti_dmsc_proc_name(client->dmsc, req->processor_id),
                          req->processor_id,
                          ti_dmsc_host_name(client->dmsc, hdr->host));

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    core = ti_dmsc_proc_core(client, hdr, req->processor_id);
    if (core >= 0 && !ti_dmsc_core_request(client->dmsc, core, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    r5 = ti_dmsc_proc_r5(client, core, req->processor_id);
    if (r5 >= 0 && !ti_dmsc_r5_request(client->dmsc, r5, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    c7x = ti_dmsc_proc_c7x(client, req->processor_id);
    if (c7x >= 0 && !ti_dmsc_c7x_request(client->dmsc, c7x, hdr->host)) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push PROC_REQUEST response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * SET_CTRL carries processor control flags, e.g. halt and reset-vector
 * latch. A core's flags are stored (ti-dmsc-proc.c) and act on nothing;
 * GET_STATUS gives them back.
 */
static void ti_dmsc_handle_proc_set_ctrl(TIDmscClient *client, TISciMsgHdr *hdr,
                                         uint16_t thread_id,
                                         const uint32_t *words, size_t nwords)
{
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    trace_dmsc_handle_proc_msg(ti_dmsc_message_name_from_id(hdr->type),
                               ((const uint8_t *)words)[sizeof(*hdr)]);
    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    if (nwords * sizeof(uint32_t) >= sizeof(TISciMsgHdr) + 9) {
        /* Packed: processor_id, control_flags_1_set, control_flags_1_clear */
        const uint8_t *p = (const uint8_t *)words + sizeof(TISciMsgHdr);
        int core = ti_dmsc_proc_core(client, hdr, p[0]);
        int r5 = ti_dmsc_proc_r5(client, core, p[0]);

        if (core >= 0 &&
            !ti_dmsc_core_set_ctrl(client->dmsc, core, hdr->host,
                                   ldl_le_p(p + 1), ldl_le_p(p + 5))) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (r5 >= 0 &&
            !ti_dmsc_r5_set_ctrl(client->dmsc, r5, hdr->host,
                                 ldl_le_p(p + 1), ldl_le_p(p + 5))) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (ti_dmsc_proc_c7x(client, p[0]) >= 0 &&
            !ti_dmsc_c7x_set_ctrl(client->dmsc, ti_dmsc_proc_c7x(client, p[0]),
                                  hdr->host, ldl_le_p(p + 1),
                                  ldl_le_p(p + 5))) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
    }
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push SET_CTRL response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * PROC_HANDOVER transfers a processor to another TISCI host. A core's
 * owner is kept (ti-dmsc-proc.c); the answer is the generic ACK/NAK.
 */
static void ti_dmsc_handover_proc(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint16_t thread_id, const uint32_t *words,
                                  size_t nwords)
{
    struct TiSciMsgReqProcHandover *req =
        (struct TiSciMsgReqProcHandover *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    trace_dmsc_handover_proc(ti_dmsc_proc_name(client->dmsc, req->processor_id),
                             req->processor_id,
                             ti_dmsc_host_name(client->dmsc, req->host_id),
                             ti_dmsc_host_name(client->dmsc, hdr->host));

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    {
        int core = ti_dmsc_proc_core(client, hdr, req->processor_id);
        int r5 = ti_dmsc_proc_r5(client, core, req->processor_id);

        if (core >= 0 &&
            !ti_dmsc_core_handover(client->dmsc, core, hdr->host,
                                   req->host_id)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (r5 >= 0 &&
            !ti_dmsc_r5_handover(client->dmsc, r5, hdr->host,
                                 req->host_id)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (ti_dmsc_proc_c7x(client, req->processor_id) >= 0 &&
            !ti_dmsc_c7x_handover(client->dmsc,
                                  ti_dmsc_proc_c7x(client, req->processor_id),
                                  hdr->host, req->host_id)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
    }
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push PROC_HANDOVER response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * SYS_RESET is a TISCI system-reset command and is normally sent without
 * AOP. Request a QEMU system reset; an AOP caller gets the bare ACK first.
 */
/* HW-VERIFY(tisci): SYS_RESET (0x0005) sent with AOP: the ACK is queued and the SoC resets at once, so the sender does not get to read a response before the reset; TI: silent (pm/sysreset does not say whether an ACK comes first); TI Linux ti_sci.c ti_sci_cmd_core_reboot (l.2189-2200) asks for one and logs "Mbox send fail" without it; check: reboot from Linux on an EVM and look at the last console lines: a "ti-sci ... Mbox send fail" line before the reset means no ACK came (as in the model); none means the firmware ACKs first */
static void ti_dmsc_handle_sys_reset(TIDmscClient *client, TISciMsgHdr *hdr,
                                     uint16_t thread_id, const uint32_t *words,
                                     size_t nwords)
{
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    trace_dmsc_handle_sys_reset(ti_dmsc_message_name_from_id(hdr->type),
                                ti_dmsc_host_name(client->dmsc, hdr->host));

    ti_dmsc_client_respond(client, &resp, sizeof(resp));
    if (client->dmsc->sys_reset) {
        client->dmsc->sys_reset(client->dmsc->sys_reset_opaque);
    } else {
        qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
    }
}

void ti_dmsc_set_sys_reset(TIDmscState *s, void (*fn)(void *opaque),
                           void *opaque)
{
    s->sys_reset = fn;
    s->sys_reset_opaque = opaque;
}

static void ti_dmsc_query_hw_caps(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint16_t thread_id, const uint32_t *words,
                                  size_t nwords)
{
    struct TiSciMsgQueryFwCapsResp resp = {0};
    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    /* HW-VERIFY(tisci): QUERY_FW_CAPS (0x0022) on the J784S4 answers GENERIC (bit 0), IO_ONLY_PLUS_DDR (6), DM split (8), LPM encrypt image (11), LPM boardcfg managed (12), IRQ and clock context lost (14, 15) and UDMAP multi channel config (16); TI: general/core QUERY_FW_CAPS lists the bits; which ones the J784S4 firmware sets is the model's reading of TI U-Boot r5/common.c, TI Linux ti_sci.c and TF-A k3_psci.c: TI's firmware is a binary and its word was not measured; check: send 0x0022 from host 12 on an EVM (TI Linux's ti_sci probe does; print the 64-bit fw_caps with a debug line in ti_sci_msg_cmd_query_fw_caps or read it in U-Boot's ti_sci) and compare bit by bit with the model's word */
    resp.fw_caps = MSG_FLAG_CAPS_GENERIC;
    if (client->dmsc->soc_data->dm_version) {
        resp.fw_caps |= MSG_FLAG_CAPS_DM_SPLIT;
        if (client->dmsc->lpm) {
            /* the J7 low-power modes: see "The J7 family's low-power" */
            resp.fw_caps |= MSG_FLAG_CAPS_LPM_IO_ONLY_PLUS_DDR |
                            MSG_FLAG_CAPS_LPM_ENCRYPT_IMAGE |
                            MSG_FLAG_CAPS_LPM_BOARDCFG_MANAGED |
                            MSG_FLAG_CAPS_LPM_IRQ_CONTEXT_LOST |
                            MSG_FLAG_CAPS_LPM_CLOCK_CONTEXT_LOST;
        }
    }
    if (client->dmsc->soc_data->rm) {
        /*
         * TISCI 12.02.03 rm_psil.txt l.272-275: RM_PSIL_MULTI_CH_WRITE "is
         * only enabled for J7 family SoCs (J784S4, ...)", behind this
         * capability, as RM_UDMAP_TX_MULTI_CH_CFG (rm_udmap.txt l.491).
         * Both are handled where RM is modelled (ti-dmsc-navss.c).
         */
        resp.fw_caps |= MSG_FLAG_CAPS_RM_UDMAP_MULTI_CH_CFG;
    }
    trace_dmsc_get_fw_caps(ti_dmsc_message_name_from_id(hdr->type),
                           ti_dmsc_host_name(client->dmsc, hdr->host));

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push FW CAPABILITIES response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * QUERY_MSMC (TISCI 12.02.03 general/core.html): the MSMC SRAM left for
 * software, start to end inclusive ("physical addressable address (byte
 * aligned)"), after the L3 cache backing RAM (board config
 * msmc_cache_size) and 64 KB of communication memory. The cache grows
 * from the top of the SRAM down (TRM 8.1.2.3.2), the 64 KB moves to just
 * below it (the page's 2 MB example: 0x10 gives end 0x700EFFFF, 0x00 gives
 * 0x701EFFFF), so end = base + size - cache - 64 KB - 1. TI's J784S4 board
 * config (0x8, 1 MB) gives 0x70000000-0x706EFFFF. Registered only for a
 * SoC with MSMC (soc_data->msmc_size).
 */
/* HW-VERIFY(tisci): QUERY_MSMC (0x0020) answers start 0x70000000 and end = 0x70000000 + 8 MB - msmc_cache_size x 128 KB - 64 KB - 1 (0x706EFFFF with TI's board config value 0x8); TI: TISCI general/core QUERY_MSMC gives the J784S4's size and step and one 2 MB worked example (0x10 gives end 0x700EFFFF, 0x00 gives 0x701EFFFF); the 64 KB and the formula are extrapolated from that example; check: at the U-Boot prompt of an EVM booted with TI's board-cfg (msmc_cache_size 0x8) send 0x0020 (TI's A72 SPL does: fdt fixup of the msmc node, see /proc/device-tree or "fdt print /bus@100000/sram@70000000" for the size): end 0x706EFFFF means the model is right */
#define TI_DMSC_MSMC_COMM_SIZE 0x10000

static void ti_dmsc_handle_query_msmc(TIDmscClient *client, TISciMsgHdr *hdr,
                                      uint16_t thread_id,
                                      const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    const TIDmscSocData *d = s->soc_data;
    struct TiSciMsgQueryMsmcResp resp = {0};
    uint64_t cache = (uint64_t)s->msmc_cache_size * d->msmc_cache_unit;
    uint64_t start = d->msmc_base;
    uint64_t end;

    if (cache + TI_DMSC_MSMC_COMM_SIZE >= d->msmc_size) {
        /*
         * All of it cache (J784S4 0x40): no SRAM is left and TI's page
         * gives no answer for it; the model NAKs (its choice).
         */
        /* HW-VERIFY(tisci): QUERY_MSMC with msmc_cache_size 0x40 (the whole 8 MB as L3 cache) is NAKed; TI: silent: general/core gives the range 0x00-0x40 and no answer for the case that no SRAM is left; check: needs a tiboot3 built with msmc_cache_size 0x40 in board-cfg.yaml; then QUERY_MSMC (0x0020) from the A72 SPL: NAK, or an ACK with what start/end */
        ti_dmsc_nak(client, hdr, "no MSMC SRAM left beside the cache");
        return;
    }
    end = d->msmc_base + d->msmc_size - cache - TI_DMSC_MSMC_COMM_SIZE - 1;
    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.msmc_start_low = (uint32_t)start;
    resp.msmc_start_high = start >> 32;
    resp.msmc_end_low = (uint32_t)end;
    resp.msmc_end_high = end >> 32;
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

static void ti_dmsc_get_version(TIDmscClient *client, TISciMsgHdr *hdr,
                                uint16_t thread_id, const uint32_t *words,
                                size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TiSciMsgVersionResp resp = {0};

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    /* HW-VERIFY(tisci): VERSION (0x0002) on a J784S4 with the SYSFW of Processor SDK 11.02 answers firmware_revision 0x000b with ABI 4.0; TI: TISCI general/core gives the reply's layout, not the numbers; 0x000b is read from the SDK 11.02 tiboot3.bin string 11.2.15--v11.02.15 (Fancy Rat) and from SYSFW 9.0.1 reporting 0x0009; check: boot Processor SDK 11.02 on the EVM and read the SPL's console line SYSFW ABI: x.y (firmware rev 0x....): 4.0 and 0x000b mean the model is right (the description string differs: the model's is its own) */
    resp.firmware_revision = s->fw_revision ? s->fw_revision :
                             s->soc_data->fw_revision;
    resp.abi_major = s->abi_major;
    resp.abi_minor = s->abi_minor;
    QEMU_BUILD_BUG_ON(sizeof(resp.firmware_description) !=
                      TI_DMSC_FW_DESC_SIZE);
    pstrcpy(resp.firmware_description, sizeof(resp.firmware_description),
            s->fw_description ? s->fw_description :
            s->soc_data->fw_description);
    trace_dmsc_get_version(ti_dmsc_message_name_from_id(hdr->type),
                           ti_dmsc_host_name(client->dmsc, hdr->host),
                           resp.firmware_description);

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push VERSION response into sec-proxy "
                      "thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_handle_get_device(TIDmscClient *client, TISciMsgHdr *hdr,
                                      uint16_t thread_id, const uint32_t *words,
                                      size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgGetDeviceReq *req = (struct TisciMsgGetDeviceReq *)words;
    struct TisciMsgGetDeviceResp resp = {0};

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    if (s->soc_data->devices) {
        if (!ti_dmsc_soc_device(s->soc_data, req->id)) {
            trace_dmsc_device_nak("GET_DEVICE", req->id);
            ti_dmsc_nak(client, hdr, "no such device");
            return;
        }
        /* the asking host's own state; the hardware's, from the PSC */
        ti_dmsc_psc_refresh(s);
        resp.current_state = ti_dmsc_dev_current(s, req->id);
        resp.programmed_state =
            *ti_dmsc_dev_host(s, req->id, ti_dmsc_host_slot(s, hdr->host));
        resp.resets = s->dev_resets[req->id];
        resp.context_loss_count = s->dev_ctx_loss[req->id];
    } else if (req->id < s->soc_data->dev_id_limit) {
        resp.current_state = s->dev_hw_state[req->id];
        resp.programmed_state = s->dev_prog_state[req->id];
    } else {
        resp.current_state = resp.programmed_state =
            TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
    }

    trace_dmsc_handle_get_device(ti_dmsc_message_name_from_id(hdr->type),
                                 ti_dmsc_host_name(s, hdr->host), req->id,
                                 ti_dmsc_dev_name(s, req->id),
                                 resp.programmed_state, resp.current_state);

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_DEVICE response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_handle_get_status(TIDmscClient *client, TISciMsgHdr *hdr,
                                      uint16_t thread_id, const uint32_t *words,
                                      size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgProcGetStatusReq *req =
        (struct TisciMsgProcGetStatusReq *)words;
    struct TisciMsgProcGetStatusResp resp = {0};
    int core, r5, c7x;

    trace_dmsc_handle_get_status(ti_dmsc_message_name_from_id(hdr->type),
                                 ti_dmsc_host_name(s, hdr->host),
                                 ti_dmsc_proc_name(s, req->processor_id),
                                 req->processor_id);

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.processor_id = req->processor_id;
    resp.bootvector_lo = 0;
    resp.bootvector_hi = 0;
    resp.config_flags_1 = 0;
    resp.control_flags_1 = 0;
    resp.status_flags_1 = 0;

    core = ti_dmsc_proc_core(client, hdr, req->processor_id);
    r5 = ti_dmsc_proc_r5(client, core, req->processor_id);
    if (core >= 0 && !ti_dmsc_core_access(s, core, hdr->host, "GET_STATUS")) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    if (r5 >= 0 && !ti_dmsc_r5_access(s, r5, hdr->host, "GET_STATUS")) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    c7x = ti_dmsc_proc_c7x(client, req->processor_id);
    if (c7x >= 0 && !ti_dmsc_c7x_access(s, c7x, hdr->host, "GET_STATUS")) {
        ti_dmsc_nak(client, hdr, "processor access refused");
        return;
    }
    if (c7x >= 0) {
        /* Stored boot vector and config; no control flags; WFI. */
        uint64_t bv = ti_dmsc_c7x_bootvector(s, c7x);

        resp.bootvector_lo = (uint32_t)bv;
        resp.bootvector_hi = (uint32_t)(bv >> 32);
        resp.config_flags_1 = ti_dmsc_c7x_config(s, c7x);
        resp.status_flags_1 = ti_dmsc_c7x_status(s, c7x);
    }
    if (r5 >= 0) {
        /* WFI for an R5 that is a CPU, else 0 (ti-dmsc-proc.c). */
        uint64_t bv = ti_dmsc_r5_bootvector(s, r5);

        resp.status_flags_1 = ti_dmsc_r5_status(s, r5);

        resp.bootvector_lo = (uint32_t)bv;
        resp.bootvector_hi = (uint32_t)(bv >> 32);
        resp.config_flags_1 = ti_dmsc_r5_config(s, r5);
        resp.control_flags_1 = ti_dmsc_r5_ctrl(s, r5);
    }
    if (core >= 0) {
        uint64_t bv = ti_dmsc_core_bootvector(s, core);

        resp.bootvector_lo = (uint32_t)bv;
        resp.bootvector_hi = (uint32_t)(bv >> 32);
        if (s->core_table->firmware_like) {
            resp.config_flags_1 = ti_dmsc_core_config(s, core);
            resp.control_flags_1 = ti_dmsc_core_ctrl(s, core);
            resp.status_flags_1 = ti_dmsc_core_status(s, core);
        }
    }

    /* The cluster's LOCKSTEP and LOCKSTEP_PERMITTED (ti-dmsc-proc.c). */
    {
        uint32_t cfg = resp.config_flags_1, sts = resp.status_flags_1;

        ti_dmsc_r5_proc_flags(s, req->processor_id, &cfg, &sts);
        resp.config_flags_1 = cfg;
        resp.status_flags_1 = sts;
    }

    if (s->soc_data->am64x_side_effects &&
        req->processor_id == SCICLIENT_PROCID_MCU_M4FSS0_C0) {
        resp.status_flags_1 |= TISCI_MSG_VAL_PROC_BOOT_STATUS_FLAG_M4F_WFI;
    }

    trace_dmsc_get_status_resp(ti_dmsc_proc_name(s, req->processor_id),
                               req->processor_id, resp.status_flags_1,
                               s->m4_running);

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push GET_STATUS response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * WAIT_PROC_BOOT_STATUS waits for processor WFE/WFI status bits. A core's
 * status is checked once (ti-dmsc-proc.c); no-response requests complete
 * without a reply. A put after it waits for WFI on its own.
 */
static uint32_t ti_dmsc_wait_status(TIDmscClient *client, TISciMsgHdr *hdr,
                                    uint8_t proc_id)
{
    TIDmscState *s = client->dmsc;
    int core = ti_dmsc_core_by_proc(s, proc_id);
    int r5 = core < 0 ? ti_dmsc_r5_by_proc(s, proc_id) : -1;
    int c7x = ti_dmsc_c7x_by_proc(s, proc_id);
    uint32_t st = core >= 0 ? ti_dmsc_core_status(s, core) :
                  c7x >= 0 ? ti_dmsc_c7x_status(s, c7x) :
                  r5 >= 0 ? ti_dmsc_r5_status(s, r5) : 0;
    uint32_t cfg_unused = 0;

    /* As GET_STATUS reports it (an R5 with its cluster's flags). */
    if (r5 >= 0) {
        ti_dmsc_r5_proc_flags(s, proc_id, &cfg_unused, &st);
    }
    return st;
}

static bool ti_dmsc_wait_met(uint32_t st, const uint8_t *p)
{
    uint32_t set_all = ldl_le_p(p + 5), set_any = ldl_le_p(p + 9);
    uint32_t clr_all = ldl_le_p(p + 13), clr_any = ldl_le_p(p + 17);

    return (st & set_all) == set_all && (!set_any || (st & set_any)) &&
           !(st & clr_all) && (!clr_any || (~st & clr_any));
}

static void ti_dmsc_wait_timer_cb(void *opaque)
{
    TIDmscState *s = opaque;

    qemu_bh_schedule(s->bh);
}

/*
 * The firmware's polling for WAIT_PROC_BOOT_STATUS (security/PROC_BOOT.html
 * "Wait for Processor Status"): delay_before_iteration_loop_start_us, then
 * up to num_wait_iterations checks delay_per_iteration_us apart; ACK once
 * num_match_iterations checks in a row matched, NAK when the iterations
 * run out. True: still polling (the timer is set), the request stays
 * queued; false: not a wait the model polls for, or done with the result
 * in wait_result for the handler. With s->lock held, from the bottom half.
 * Virtual time only: the "register operations and code overheads" add
 * nothing; checks with no delay between them are done at one instant.
 */
static bool ti_dmsc_wait_pending(TIDmscClient *client,
                                 const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    /* A secure client's first word is the secure header, as in handle_one */
    const uint32_t *msg = words + (client->secure && nwords ? 1 : 0);
    const TISciMsgHdr *hdr = (const TISciMsgHdr *)msg;
    const uint8_t *p = (const uint8_t *)msg + sizeof(TISciMsgHdr);
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    bool polled;

    nwords -= msg - words;
    if (nwords * sizeof(uint32_t) < sizeof(TISciMsgHdr) + 21 ||
        hdr->type != TISCI_MSG_WAIT_PROC_BOOT_STATUS) {
        return false;
    }
    polled = (ti_dmsc_core_by_proc(s, p[0]) >= 0 &&
              s->core_table->firmware_like) ||
             ti_dmsc_r5_by_proc(s, p[0]) >= 0 ||
             ti_dmsc_c7x_by_proc(s, p[0]) >= 0;
    if (!polled || !p[1] || !p[2] ||
        !(ldl_le_p(p + 5) | ldl_le_p(p + 9) | ldl_le_p(p + 13) |
          ldl_le_p(p + 17))) {
        return false;       /* the handler answers (NAK or no core) */
    }
    if (!s->wait_timer) {
        s->wait_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     ti_dmsc_wait_timer_cb, s);
    }
    if (!s->wait_active) {
        s->wait_active = true;
        s->wait_result = -1;
        s->wait_iter_left = p[1];
        s->wait_match = 0;
        s->wait_next_ns = now + p[4] * (int64_t)SCALE_US;
    }
    while (now >= s->wait_next_ns) {
        if (ti_dmsc_wait_met(ti_dmsc_wait_status(client, NULL, p[0]), p)) {
            s->wait_match++;
        } else {
            s->wait_match = 0;
        }
        s->wait_iter_left--;
        if (s->wait_match >= p[2] || !s->wait_iter_left) {
            s->wait_active = false;
            s->wait_result = s->wait_match >= p[2];
            return false;
        }
        s->wait_next_ns = now + p[3] * (int64_t)SCALE_US;
        if (!p[3]) {
            continue;
        }
    }
    timer_mod(s->wait_timer, s->wait_next_ns);
    return true;
}

static void ti_dmsc_handle_wait_proc_boot_status(TIDmscClient *client,
                                                 TISciMsgHdr *hdr,
                                                 uint16_t thread_id,
                                                 const uint32_t *words,
                                                 size_t nwords)
{
    struct TisciMsgReqWaitProcBootStatus *req =
        (struct TisciMsgReqWaitProcBootStatus *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    trace_dmsc_handle_wait_proc_boot_status(
        ti_dmsc_message_name_from_id(hdr->type),
        ti_dmsc_host_name(client->dmsc, hdr->host),
        ti_dmsc_proc_name(client->dmsc, req->processor_id), req->processor_id);

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    {
        /*
         * Packed: processor_id, four u8 iteration counts and delays, then
         * status_flags_1 set_all, set_any, clr_all, clr_any (u32 each).
         * A core answers at once: ACK if its status matches, else NAK
         * (the firmware would poll, then time out).
         */
        const uint8_t *p = (const uint8_t *)words + sizeof(TISciMsgHdr);
        int core = ti_dmsc_proc_core(client, hdr, p[0]);
        int r5 = ti_dmsc_proc_r5(client, core, p[0]);
        int c7x = ti_dmsc_proc_c7x(client, p[0]);

        /*
         * security/PROC_BOOT.html WAIT_STATUS, Warning: "At least one of
         * status_flags_1_set_all_wait, status_flags_1_set_any_wait,
         * status_flags_1_clr_all_wait or status_flags_1_clr_any_wait must
         * be requested." None requested (all four 0, or the message too
         * short to hold them): NAK.
         */
        if (nwords * sizeof(uint32_t) < sizeof(TISciMsgHdr) + 21 ||
            !(ldl_le_p(p + 5) | ldl_le_p(p + 9) | ldl_le_p(p + 13) |
              ldl_le_p(p + 17))) {
            /* HW-VERIFY(tisci): WAIT_PROC_BOOT_STATUS (0xc401) with all four status masks 0 is NAKed; TI: security/PROC_BOOT WAIT_STATUS warning: "At least one of status_flags_1_set_all_wait, ... must be requested"; the NAK is the reading of "must"; check: PROC_REQUEST (0xc000) an R5F processor (e.g. 0x06) from host 12, send 0xc401 with the four masks 0 and a short timeout: NAK means the model is right */
            ti_dmsc_nak(client, hdr, "no status flag requested");
            return;
        }
        /* "num_wait_iterations u8 1-255", "num_match_iterations u8 1-255" */
        if (!p[1] || !p[2]) {
            ti_dmsc_nak(client, hdr, "iteration count 0");
            return;
        }
        if (core >= 0 &&
            !ti_dmsc_core_access(client->dmsc, core, hdr->host,
                                 "WAIT_PROC_BOOT_STATUS")) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (r5 >= 0 &&
            !ti_dmsc_r5_access(client->dmsc, r5, hdr->host,
                               "WAIT_PROC_BOOT_STATUS")) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (c7x >= 0 &&
            !ti_dmsc_c7x_access(client->dmsc, c7x, hdr->host,
                                "WAIT_PROC_BOOT_STATUS")) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (((core >= 0 && client->dmsc->core_table->firmware_like) ||
             r5 >= 0 || c7x >= 0) &&
            nwords * sizeof(uint32_t) >= sizeof(TISciMsgHdr) + 21) {
            /*
             * The polling's result (ti_dmsc_wait_pending()); one check now
             * for a request that did not come through the queue.
             */
            TIDmscState *s = client->dmsc;
            uint32_t st = ti_dmsc_wait_status(client, hdr, p[0]);
            bool met = s->wait_result >= 0 ? s->wait_result :
                       ti_dmsc_wait_met(st, p);

            s->wait_result = -1;
            trace_dmsc_core_wait(core, st, ldl_le_p(p + 5),
                                 ldl_le_p(p + 13), met);
            if (!met) {
                ti_dmsc_nak(client, hdr, "processor status not reached");
                return;
            }
        }
    }
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push WAIT_PROC_BOOT_STATUS response "
                      "into sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

static void ti_dmsc_handle_set_device_state(TIDmscClient *client,
                                            TISciMsgHdr *hdr,
                                            uint16_t thread_id,
                                            const uint32_t *words,
                                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgSetDeviceReq *req = (struct TisciMsgSetDeviceReq *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);
    bool board_off = false;
    bool r5_was_on = false;
    int r5 = ti_dmsc_r5_by_dev(s, req->id);
    uint8_t state = req->state, *hstate;
    size_t slot;

    /* the boot hold and "was on" from the PSCs before this request */
    ti_dmsc_psc_sync(s);
    trace_dmsc_handle_set_device_state(ti_dmsc_message_name_from_id(hdr->type),
                                       ti_dmsc_host_name(s, hdr->host),
                                       req->id, ti_dmsc_dev_name(s, req->id),
                                       ti_dmsc_device_state_to_str(req->state),
                                       hdr->flags);

    {
        int core = ti_dmsc_core_by_dev(s, req->id);

        if (core >= 0 &&
            !ti_dmsc_core_access(s, core, hdr->host, "SET_DEVICE")) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
    }
    if (s->soc_data->devices) {
        /*
         * Programmed (software) state and current (hardware) state apart;
         * the flags, MSG_FLAG_DEVICE_EXCLUSIVE among them, are accepted.
         */
        if (!ti_dmsc_soc_device(s->soc_data, req->id) ||
            req->state > TISCI_MSG_VALUE_DEVICE_SW_STATE_ON) {
            trace_dmsc_device_nak("SET_DEVICE", req->id);
            ti_dmsc_nak(client, hdr, "no such device or state");
            return;
        }
        slot = ti_dmsc_host_slot(s, hdr->host);
        hstate = ti_dmsc_dev_host(s, req->id, slot);
        if (req->state != TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
            /* TISCI pm/devices.html, MSG_FLAG_DEVICE_EXCLUSIVE */
            if (s->dev_excl[req->id] &&
                s->dev_excl[req->id] != hdr->host + 1) {
                ti_dmsc_nak(client, hdr, "device claimed exclusively by "
                            "another host");
                return;
            }
            for (size_t h = 0; (hdr->flags & TISCI_MSG_FLAG_DEVICE_EXCLUSIVE)
                 && h < ti_dmsc_dev_hosts(s); h++) {
                if (h != slot && *ti_dmsc_dev_host(s, req->id, h) !=
                    TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
                    ti_dmsc_nak(client, hdr, "exclusive claim of a device "
                                "another host holds");
                    return;
                }
            }
        }
        {
            uint8_t old = *hstate, comb;

            *hstate = req->state;
            comb = ti_dmsc_dev_combined(s, req->id);
            *hstate = old;
            if (!ti_dmsc_r5_order_ok(s, req->id, comb)) {
                ti_dmsc_nak(client, hdr, "R5 split mode core order");
                return;
            }
        }
        /* TF-A's put of BOARD0, the host's own ON to off (see below) */
        board_off = req->id == TISCI_DEV_BOARD0 &&
            *hstate == TISCI_MSG_VALUE_DEVICE_SW_STATE_ON &&
            req->state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF;
        r5_was_on = r5 >= 0 && ti_dmsc_r5_dev_on(s, r5);
        *hstate = req->state;
        if (req->state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF) {
            if (s->dev_excl[req->id] == hdr->host + 1) {
                s->dev_excl[req->id] = 0;
            }
        } else if (hdr->flags & TISCI_MSG_FLAG_DEVICE_EXCLUSIVE) {
            s->dev_excl[req->id] = hdr->host + 1;
        }
        s->dev_flags[req->id] = hdr->flags &
            (TISCI_MSG_FLAG_DEVICE_WAKE_ENABLED |
             TISCI_MSG_FLAG_DEVICE_RESET_ISO |
             TISCI_MSG_FLAG_DEVICE_EXCLUSIVE);
        s->dev_prog_state[req->id] = state = ti_dmsc_dev_combined(s, req->id);
        if (s->dev_hw_state[req->id] == TISCI_MSG_VALUE_DEVICE_HW_STATE_ON &&
            state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF &&
            !ti_dmsc_psc_driven(s, req->id)) {
            s->dev_ctx_loss[req->id]++;
        }
        s->dev_hw_state[req->id] =
            state == TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF ?
            TISCI_MSG_VALUE_DEVICE_HW_STATE_OFF :
            TISCI_MSG_VALUE_DEVICE_HW_STATE_ON;
        /* the C7x is told below, once (ti_dmsc_c7x_dev_state()) */
        s->c7x_psc_defer = true;
        ti_dmsc_psc_update_dev(s, req->id);
        s->c7x_psc_defer = false;
    } else if (req->id < s->soc_data->dev_id_limit) {
        s->dev_hw_state[req->id] = s->dev_prog_state[req->id] = req->state;
    }

    if (s->soc_data->am64x_side_effects) {
        if (req->id == TISCI_DEV_MCU_M4FSS0_CORE0 &&
            req->state != TISCI_MSG_VALUE_DEVICE_SW_STATE_ON) {
            s->m4_running = false;
        }

    }

    /*
     * SET_DEVICE ON releases a core at the vector captured by SET_CONFIG,
     * in EL3/AArch64; a put stops it (ti-dmsc-proc.c).
     */
    {
        int core = ti_dmsc_core_by_dev(s, req->id);

        if (core >= 0) {
            ti_dmsc_core_set_device(s, core, state);
        }
    }
    /*
     * An R5 that is a CPU runs or stops with its device; powered on, its
     * TCMs are zeroed first (ti-dmsc-proc.c).
     */
    ti_dmsc_r5_tisci_power(s, r5, r5_was_on);
    ti_dmsc_c7x_dev_state(s, req->id, state);   /* C7x mock link */

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push SET_DEVICE response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }

    /*
     * TF-A's PSCI SYSTEM_OFF on K3 is "the system shutdown request": a put
     * (AUTO_OFF) of the board device, 157 BOARD0, which its BL31 setup got
     * at boot, then WFI for ever (TF-A plat/ti/k3/common/k3_psci.c
     * k3_system_off(), k3_bl31_setup.c; PLAT_BOARD_DEVICE_ID 157 for J784S4).
     * The system firmware then powers the board off; here, a QEMU shutdown,
     * on the ON to off change only.
     */
    /* HW-VERIFY(tisci): a put (SET_DEVICE AUTO_OFF, no response asked) of device 157 BOARD0 by the host that had it ON powers the board off; TI: silent in the TISCI pages held; from TI's TF-A k3_psci.c k3_system_off(), which sends this put as "the system shutdown request" (PLAT_BOARD_DEVICE_ID 157) and then waits in WFI; check: poweroff from Linux on an EVM or AM69 SK and watch the PMIC rails or the board's power LED: off means the firmware acts on the put (the model exits QEMU); a board that stays powered in WFI means it does not */
    if (board_off) {
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
    }
}

static void ti_dmsc_handle_set_device_resets(TIDmscClient *client,
                                             TISciMsgHdr *hdr,
                                             uint16_t thread_id,
                                             const uint32_t *words,
                                             size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgSetDeviceResetsReq *req =
        (struct TisciMsgSetDeviceResetsReq *)words;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    ti_dmsc_psc_sync(s);
    trace_dmsc_handle_set_device_resets(ti_dmsc_message_name_from_id(hdr->type),
                                        ti_dmsc_host_name(s, hdr->host),
                                        req->id, ti_dmsc_dev_name(s, req->id),
                                        req->resets);

    if (s->soc_data->devices) {
        int r5 = ti_dmsc_r5_by_dev(s, req->id);
        bool r5_was_on;

        if (!ti_dmsc_soc_device(s->soc_data, req->id)) {
            trace_dmsc_device_nak("SET_DEVICE_RESETS", req->id);
            ti_dmsc_nak(client, hdr, "no such device");
            return;
        }
        if (!ti_dmsc_r5_lrst_order_ok(s, req->id, req->resets)) {
            ti_dmsc_nak(client, hdr, "R5 split mode reset order");
            return;
        }
        r5_was_on = r5 >= 0 && ti_dmsc_r5_dev_on(s, r5);
        s->dev_resets[req->id] = req->resets;
        /* bit 0 LRST, bit 1 MRST on the device's LPSCs (see above) */
        ti_dmsc_psc_update_dev(s, req->id);
        /*
         * An R5's local reset (bit 0) stops or releases it; a MAIN R5F
         * whose module reset (bit 1) ends powered on with its LPSC's edge.
         */
        ti_dmsc_r5_tisci_power(s, r5, r5_was_on);
    }

    if (s->soc_data->am64x_side_effects &&
        req->id == TISCI_DEV_MCU_M4FSS0_CORE0) {
        s->m4_running = !(req->resets);
        if (req->resets == 1) {
            arm_set_cpu_off(s->m4_cpu_id);
        } else {
            arm_set_cpu_on_and_reset(s->m4_cpu_id);
        }
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push SET_DEVICE_RESETS response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * Resource management. SoCs without an RM table (the AM64x) NAK all three
 * messages, logged as unimplemented once per message type.
 */
static void ti_dmsc_rm_unimp(TIDmscClient *client, TISciMsgHdr *hdr)
{
    ti_dmsc_log_unimp(client->dmsc, hdr->type, "resource management");
    ti_dmsc_nak(client, hdr, "resource management not modelled");
}

static int ti_dmsc_u16_cmp(const void *a, const void *b)
{
    return *(const uint16_t *)a - *(const uint16_t *)b;
}

/*
 * RM_GET_RESOURCE_RANGE: the requesting host's (or the secondary host's)
 * ranges from the SoC's RM table; a type with no row for that host, or of
 * a device the model holds back (see ti-dmsc-j784s4-rm.c), gets a NAK.
 */
static void ti_dmsc_handle_rm_range(TIDmscClient *client, TISciMsgHdr *hdr,
                                    uint16_t thread_id, const uint32_t *words,
                                    size_t nwords)
{
    TIDmscState *s = client->dmsc;
    const struct TisciMsgGetResourceRangeReq *req =
        (const struct TisciMsgGetResourceRangeReq *)words;
    struct TisciMsgGetResourceRangeResp resp = {0};
    uint8_t host = req->secondary_host == TISCI_MSG_RM_SECONDARY_HOST_INVALID ?
                   hdr->host : req->secondary_host;
    TIDmscRmAnswer ans;

    trace_dmsc_handle_rm_range(ti_dmsc_host_name(s, hdr->host),
                               req->type, ti_dmsc_dev_name(s, req->type),
                               req->subtype, req->secondary_host);
    if (!s->soc_data->rm) {
        ti_dmsc_rm_unimp(client, hdr);
        return;
    }
    if (s->soc_data->resasg_types &&
        !bsearch(&(uint16_t){ (req->type & 0x3ff) << 6 |
                              (req->subtype & 0x3f) },
                 s->soc_data->resasg_types, s->soc_data->num_resasg_types,
                 sizeof(uint16_t), ti_dmsc_u16_cmp)) {
        /*
         * TI PDK tisci_rm_core.h l.62-68 (and BOARDCFG_RM.html): "Unique
         * types which do not map to an SoC resource will not be NACK'd.
         * Instead the tisci_msg_rm_get_resource_range_resp:range_start and
         * tisci_msg_rm_get_resource_range_resp:range_num values are both
         * zeroed." The SoC's types: TISCI 5_soc_doc resasg_types.html.
         */
        memset(&ans, 0, sizeof(ans));
    } else if (!ti_dmsc_rm_table_range(s->rm, req->type, req->subtype, host,
                                     &ans) &&
               host == TI_DMSC_RM_HOST_ID_ALL) {
        /*
         * No HOST_ID_ALL row: an ACK with empty ranges. TI's PDK Sciclient
         * asks HOST_ID_ALL for every router on an interrupt route and
         * drops the route on a NAK (sciclient_rm_irq.c,
         * Sciclient_rmIrqRouteValidate()), and no RM board configuration
         * of TI's has a HOST_ID_ALL row for the main NAVSS router's
         * outputs (U-Boot rm-cfg.yaml, PDK sciclient_defaultBoardcfg_rm.c),
         * yet its IPC sets up its mailbox route on a real J784S4: the real
         * firmware must ACK (inferred from that; not found in the
         * TISCI pages held, downloads/tisci-rm-doc). The evidence covers router
         * 283
         * only, the answer any type: traced with the type and subtype, so
         * that a firmware taking "0 resources" for a real answer shows.
         */
        memset(&ans, 0, sizeof(ans));
        /* HW-VERIFY(tisci): RM_GET_RESOURCE_RANGE (0x1500) for HOST_ID_ALL (128) with no HOST_ID_ALL row of that type is ACKed with range_num 0, while any other host without a row is NAKed; TI: silent in the TISCI pages held; inferred from TI's PDK Sciclient_rmIrqRouteValidate(), which drops a route on a NAK for HOST_ID_ALL, and no TI RM board configuration having such a row for router 283, yet IPC working on a board; check: from an R5F or A72 test program send 0x1500 with type 283 (main NAVSS interrupt router) subtype 0, secondary_host 128: ACK with zero ranges means the model is right */
        trace_dmsc_rm_range_all_empty(req->type & 0x3ff, req->subtype & 0x3f,
                                      hdr->host);
    } else if (!ti_dmsc_rm_table_range(s->rm, req->type, req->subtype,
                                     host, &ans)) {
        trace_dmsc_rm_range_none(req->type & 0x3ff, req->subtype & 0x3f,
                                 host);
        ti_dmsc_nak(client, hdr, "no range for this host and type");
        return;
    }
    trace_dmsc_rm_range(req->type & 0x3ff, req->subtype & 0x3f, host,
                        ans.start, ans.num, ans.start_sec, ans.num_sec);
    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.range_start = ans.start;
    resp.range_num = ans.num;
    resp.range_start_sec = ans.start_sec;
    resp.range_num_sec = ans.num_sec;
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

static TIK3IntrState *ti_dmsc_router(TIDmscState *s, uint16_t dev_id)
{
    for (int i = 0; i < TI_DMSC_MAX_ROUTERS; i++) {
        if (s->intr[i] && s->intr[i]->tisci_dev_id == dev_id) {
            return s->intr[i];
        }
    }
    return NULL;
}

/* Whether @host (or HOST_ID_ALL) holds @v of @dev's @subtype. */
static bool ti_dmsc_rm_holds(TIDmscState *s, uint16_t dev, uint8_t subtype,
                             uint8_t host, uint32_t v)
{
    const uint8_t hosts[] = { host, TI_DMSC_RM_HOST_ID_ALL };
    TIDmscRmAnswer ans;

    for (int i = 0; i < ARRAY_SIZE(hosts); i++) {
        if (ti_dmsc_rm_table_range(s->rm, dev, subtype, hosts[i], &ans) &&
            ((v >= ans.start && v - ans.start < ans.num) ||
             (v >= ans.start_sec && v - ans.start_sec < ans.num_sec))) {
            return true;
        }
    }
    return false;
}

/*
 * A ring of a ring accelerator: TISCI resasg_types.html subtypes 1-8
 * (RA_GP, RA_UDMAP_RX, RA_UDMAP_TX, RA_UDMAP_TX_EXT, and the high and
 * ultra-high capacity UDMAP rings).
 */
static bool ti_dmsc_rm_holds_ring(TIDmscState *s, uint16_t dev, uint8_t host,
                                  uint32_t ring)
{
    for (uint8_t subtype = 1; subtype <= 8; subtype++) {
        if (ti_dmsc_rm_holds(s, dev, subtype, host, ring)) {
            return true;
        }
    }
    return false;
}

static TIK3IntaState *ti_dmsc_inta(TIDmscState *s, uint16_t dev_id)
{
    for (int i = 0; i < TI_DMSC_MAX_INTA; i++) {
        if (s->inta[i] && object_property_get_uint(OBJECT(s->inta[i]),
                                                   "tisci-dev-id",
                                                   &error_abort) == dev_id) {
            return s->inta[i];
        }
    }
    return NULL;
}

/* Whether global event @gevt is in INTA @ia's source event range */
static bool ti_dmsc_inta_has_event(TIK3IntaState *ia, uint32_t gevt)
{
    uint64_t base = object_property_get_uint(OBJECT(ia), "event-base",
                                             &error_abort);
    uint64_t n = object_property_get_uint(OBJECT(ia), "num-events",
                                          &error_abort);

    return gevt >= base && gevt - base < n;
}

/*
 * An event-form RM_IRQ_SET that is ACKed enables the VINT status bit it
 * mapped, and an RM_IRQ_RELEASE disables it (TISCI rm_irq.html,
 * TISCI_MSG_RM_IRQ_SET: "each time an event is mapped to a VINT status bit
 * the mapping is enabled after it is configured. The OS can manipulate the
 * status bit's enable/disable setting on-the-fly via the VINT's real-time
 * registers"). TI's PDK UDMA driver on an R5 relies on it: Udma_eventRegister
 * never writes ENABLE_SET (udma_event.c; only Udma_eventEnable() does).
 */
/* HW-VERIFY(tisci): RM_IRQ_SET in the event-map form sets the VINT's enable bit for vint_status_bit (ENABLE_SET) and leaves its status as it is; RM_IRQ_RELEASE clears that enable bit; TI: TISCI rm_irq.html (TISCI_MSG_RM_IRQ_SET) says the mapping "is enabled after it is configured", silent on the status and on what RELEASE does to the enable; PDK sciclient_rm_csl.c (the SoC-less CSL RM) maps, clears the status (CSL_intaggrClrIntr) and enables on set (l.488-492) and disables on release (l.787); check: on an EVM from Linux, after the kernel's udma/inta probe, read a VINT's ENABLE_SET (e.g. main INTA 0x33D00000 + v*0x1000) for a VINT a driver has requested but not yet unmasked, or run TI's PDK udma_memcpy_testapp_freertos_mcu1_0, whose completion interrupt arrives only if the bit is enabled by TIFS/DM */
static void ti_dmsc_rm_irq_enable(TIK3IntaState *ia,
                                  const struct TisciMsgManageIrqReq *req,
                                  bool set)
{
    ti_k3_inta_set_enable(ia, req->vint, req->vint_status_bit, set);
}

static TIK3RingaccState *ti_dmsc_ringacc(TIDmscState *s, uint16_t dev_id)
{
    for (int i = 0; i < TI_DMSC_MAX_NAVSS; i++) {
        if (s->ringacc[i] && object_property_get_uint(OBJECT(s->ringacc[i]),
                                                      "tisci-dev-id",
                                                      &error_abort) ==
                             dev_id) {
            return s->ringacc[i];
        }
    }
    return NULL;
}

/* RM_IRQ_SET's event-map form, Linux's ti_sci_cmd_set_event_map(). */
#define TI_DMSC_RM_IRQ_EVENT_PARAMS (TISCI_MSG_RM_IRQ_IA_ID_VALID | \
                                     TISCI_MSG_RM_IRQ_VINT_VALID | \
                                     TISCI_MSG_RM_IRQ_GLOBAL_EVENT_VALID | \
                                     TISCI_MSG_RM_IRQ_VINT_STATUS_BIT_VALID)

/* INTA subtypes, TISCI resasg_types.html. */
#define TI_DMSC_RM_IA_VINT              0x0a
#define TI_DMSC_RM_RA_MONITORS          0x0b
/*
 * A ring accelerator's event sources (TISCI interrupt_cfg; TI PDK
 * sciclient_fmwMsgParams.h TISCI_RINGACC0_*_IRQ_SRC_IDX_START): its
 * rings' OES at 0, its ring monitors' at 1024, the error OES at 2048.
 */
#define TI_DMSC_RA_MON_SRC_IDX          1024
#define TI_DMSC_RA_EOES_SRC_IDX         2048
#define TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT 0x0d

/*
 * RM_IRQ_SET and RM_IRQ_RELEASE in the event-map form (valid_params
 * ia_id, vint, global_event, vint_status_bit; Linux's
 * ti_sci_cmd_set_event_map()): the source src_id/src_index sends
 * global_event, which the INTA ia_id maps to bit vint_status_bit of vint.
 * Checked: ia_id a linked INTA, src_id a linked ring accelerator, src_index
 * one of the host's rings, vint and global_event in the host's IA_VINT and
 * GLOBAL_EVENT_SEVT ranges, the bit below 64. SET NAKs a ring that
 * already has an event (logged as a guest error; the firmware's rule is
 * a choice, not found in TISCI rm_irq: one event per
 * source, so no stale INTA map is left), then maps
 * the event and sets the ring's event (a non-empty ring raises the bit at
 * once). RELEASE NAKs a ring that doesn't carry global_event, before it
 * touches the INTA, and a map that isn't there; then it unmaps and clears
 * the ring's event. A linked UDMAP is a source too (src_id its TISCI id,
 * J784S4 319 and 329): src_index a tchan, or rchan-event-base (0x400) +
 * an rchan, of the host's channel rows (Linux's TR event of a slave
 * TR-mode channel, k3-udma.c's irq_udma_idx), a channel's error event
 * (TEOES 512 + tchan, REOES 1152 + rchan), or the flow ID firewall's
 * RFLOWFWOES (1280) for the GLOBAL_CONFIG owner (PDK sciclient soc/V6
 * sciclient_fmwMsgParams.h l.360-364, udma_event.c l.1126-1135); it is
 * mapped like a ring's and the register keeps its global event
 * (ti_k3_udmap_set_event()).
 * Either linked ring accelerator is a source, found by its TISCI id
 * (J784S4: main 315, MCU 328); ia_id must be an INTA its events reach:
 * with the SoC's event route (J784S4) any INTA whose range holds
 * global_event (TI's PDK uses the MCU INTA 331 on MCU1_0 for both ring
 * accelerators, TI Linux the main INTA 321 for both), else its "inta"
 * link; a mismatch NAKs, a choice not found in TISCI rm_irq.
 */
/*
 * The event-map form with an unmapped event source (J784S4: the BCDMA
 * CSI, whose events Linux maps with src_id = the INTA's own id and
 * src_index the BCDMA's event index, TI Linux irq-ti-sci-inta.c:120-140,
 * k3-udma.c:1927-1934).  The INTA's UNMAP entry (sheet 214,
 * UDMASS_INTA0_CFG_UNMAP UENTRY UMAPIDX, "the index of the outgoing
 * global event") is written as SYSFW writes it (UMAPIDX = global_event
 * on SET, FFFFh on RELEASE), and the BCDMA's event slot holds the same
 * global event, which the BCDMA model sends.  Checked as for a
 * ring: the channel and vint and global event the host's, the bit below
 * 64, one event per source.
 */
static void ti_dmsc_rm_irq_bcdma(TIDmscClient *client, TISciMsgHdr *hdr,
                                 const struct TisciMsgManageIrqReq *req,
                                 uint8_t host, TIK3IntaState *ia,
                                 struct TIJ784S4BcdmaCsiState *bc, int slot)
{
    TIDmscState *s = client->dmsc;
    bool set = hdr->type == TISCI_MSG_RM_IRQ_SET;
    TISciMsgHdr resp;

    if (slot < 0) {
        ti_dmsc_nak(client, hdr, "src_index is not an event of the host's "
                    "BCDMA channels");
    } else if (!ti_dmsc_rm_holds(s, req->ia_id, TI_DMSC_RM_IA_VINT, host,
                                 req->vint)) {
        ti_dmsc_nak(client, hdr, "vint outside the host's VINTs");
    } else if (!ti_dmsc_rm_holds(s, req->ia_id,
                                 TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT, host,
                                 req->global_event)) {
        ti_dmsc_nak(client, hdr, "global_event outside the host's events");
    } else if (req->vint_status_bit >= TI_K3_INTA_BITS_PER_VINT) {
        ti_dmsc_nak(client, hdr, "vint_status_bit past 63");
    } else if (set && bc->event[slot] != TI_K3_EVENT_NONE) {
        /* HW-VERIFY(tisci): RM_IRQ_SET in the event-map form (valid_params 0x3c) for a ring or channel that already has a global event programmed is NAKed (one event per source); TI: not found in TISCI rm_irq (a model choice, so that no stale INTA map is left); check: from host 12 map a ring of its range (src_id 315) to a VINT/global event twice with two different global_event values: a NAK for the second means the model is right */
        ti_dmsc_nak(client, hdr, "source already has an event");
    } else if (set && !ti_k3_inta_map_event(ia, req->global_event,
                                            req->vint,
                                            req->vint_status_bit)) {
        ti_dmsc_nak(client, hdr, "INTA refused the event map");
    } else if (!set && bc->event[slot] != req->global_event) {
        ti_dmsc_nak(client, hdr, "source does not send global_event");
    } else if (!set && !ti_k3_inta_unmap_event(ia, req->global_event,
                                               req->vint,
                                               req->vint_status_bit)) {
        ti_dmsc_nak(client, hdr, "event not mapped so");
    } else {
        ti_k3_inta_set_unmap(ia, req->src_index, set ? req->global_event :
                             TI_K3_EVENT_NONE);
        ti_bcdma_csi_set_event(bc, slot, set ? req->global_event :
                               TI_K3_EVENT_NONE);
        ti_dmsc_rm_irq_enable(ia, req, set);
        resp = ti_dmsc_set_resp_flags(hdr, 0);
        ti_dmsc_client_respond(client, &resp, sizeof(resp));
    }
}

/*
 * Event sources whose OES the firmware leaves to the host: NAVSS0_TIMERMGR_0
 * and _1. They have OES registers (TRM SPRUJ52E 11.2.2.6, Output Event
 * Lookup: OES_EVENTIDX_j, one event number per timer, at CFG_OES
 * 0x30F00000/0x30F01000; hw/timer/ti-k3-timermgr.c), but TI's RM
 * registers no OES handler for them: PDK 11.02.02.10 sciclient rm_pm_hal
 * rm/drivers/irq/soc/j784s4/irq_cfg.c lists both in evt_rt_srcs, and only
 * the ring accelerators, UDMAPs, proxies and IAs call
 * rm_irq_oes_src_register(); rm_irq.c irq_vint_map() then maps
 * global_event to vint/bit in the INTA without touching an OES ("Not a
 * failure if device has no OES handlers registered. Just let user program
 * OES in this case"), irq_vint_unmap() removes the map, and
 * irq_program_oes_register() / irq_clear_oes_register() (the OES-only
 * form) only validate global_event. The host writes OES_EVENTIDX_j
 * itself. TI's PDK UDMA driver uses TIMERMGR_0 as the source of a DRU
 * channel's TR event map for that reason (udma_soc.c l.817-818,
 * udma_event.c l.1073-1080, src_index 0) and programs the DRU's event
 * itself.
 */
static bool ti_dmsc_no_oes_source(TIDmscState *s, uint16_t src_id)
{
    for (size_t i = 0; i < s->soc_data->num_no_oes_evt_srcs; i++) {
        if (s->soc_data->no_oes_evt_srcs[i] == src_id) {
            return true;
        }
    }
    return false;
}

static void ti_dmsc_rm_irq_no_oes(TIDmscClient *client, TISciMsgHdr *hdr,
                                  const struct TisciMsgManageIrqReq *req,
                                  uint8_t host, TIK3IntaState *ia)
{
    TIDmscState *s = client->dmsc;
    bool set = hdr->type == TISCI_MSG_RM_IRQ_SET;
    TISciMsgHdr resp;
    bool done;

    /* HW-VERIFY(tisci): RM_IRQ_SET/RELEASE in the event-map form (valid_params 0x3c) with src_id NAVSS0_TIMERMGR_0 (317) or _1 (318) maps or unmaps global_event to vint/bit in the INTA (enabled on set) for any src_index and writes no OES_EVENTIDX_j, several events may name one source, and the host's VINT and global event ranges and the INTA's range are checked as for rings; TI: PDK 11.02.02.10 rm_pm_hal rm_irq.c irq_vint_map()/irq_vint_unmap() with no OES handler registered for 317/318 (j784s4 irq_cfg.c evt_rt_srcs), the DM firmware's source; TIFS's own copy of RM is not published; check: on an EVM send RM_IRQ_SET src 317 index 5, ia 310 (MODSS_INTA_0), vint 0, global_event 20480, bit 0 from host 12 and read OES_EVENTIDX_5 at 0x30F00014: FFFFh (unchanged) with an ACK means the model is right; TI's PDK udma_dru_testapp_freertos_mcu2_0 passes its TR event registration only if 317 is ACKed */
    if (!ti_dmsc_inta_has_event(ia, req->global_event)) {
        ti_dmsc_nak(client, hdr, "global_event is not the INTA's");
        return;
    }
    if (!ti_dmsc_rm_holds(s, req->ia_id, TI_DMSC_RM_IA_VINT, host,
                          req->vint)) {
        ti_dmsc_nak(client, hdr, "vint outside the host's VINTs");
        return;
    }
    if (!ti_dmsc_rm_holds(s, req->ia_id, TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT,
                          host, req->global_event)) {
        ti_dmsc_nak(client, hdr, "global_event outside the host's events");
        return;
    }
    if (req->vint_status_bit >= TI_K3_INTA_BITS_PER_VINT) {
        ti_dmsc_nak(client, hdr, "vint_status_bit past 63");
        return;
    }
    if (set) {
        done = ti_k3_inta_map_event(ia, req->global_event, req->vint,
                                    req->vint_status_bit) ||
               (client->forward &&
                ti_k3_inta_event_mapped(ia, req->global_event, req->vint,
                                        req->vint_status_bit));
    } else {
        done = ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                      req->vint_status_bit) ||
               client->forward;
    }
    if (!done) {
        ti_dmsc_nak(client, hdr, set ? "INTA refused the event map" :
                    "event not mapped so");
        return;
    }
    trace_dmsc_rm_irq_event(set ? "host-OES source set" :
                            "host-OES source release",
                            req->src_id, req->src_index, req->ia_id,
                            req->vint, req->global_event,
                            req->vint_status_bit, host);
    ti_dmsc_rm_irq_enable(ia, req, set);
    resp = ti_dmsc_set_resp_flags(hdr, 0);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

static void ti_dmsc_rm_irq_event(TIDmscClient *client, TISciMsgHdr *hdr,
                                 const struct TisciMsgManageIrqReq *req,
                                 uint8_t host)
{
    TIDmscState *s = client->dmsc;
    bool set = hdr->type == TISCI_MSG_RM_IRQ_SET;
    TIK3RingaccState *ra, *src_ra;
    TIK3UdmapState *u;
    TIK3IntaState *ia;
    TISciMsgHdr resp;
    bool owned = false;
    struct TIJ784S4BcdmaCsiState *bc;
    int slot, mon;
    uint32_t cur;

    trace_dmsc_rm_irq_event(set ? "set" : "release", req->src_id,
                            req->src_index, req->ia_id, req->vint,
                            req->global_event, req->vint_status_bit, host);
    ia = ti_dmsc_inta(s, req->ia_id);
    if (!ia) {
        ti_dmsc_nak(client, hdr, "ia_id is not a modelled INTA");
        return;
    }
    ra = ti_dmsc_ringacc(s, req->src_id);
    u = ra ? NULL : ti_dmsc_navss_event_udmap(s, req->src_id, host,
                                              req->src_index, &owned);
    bc = ra || u ? NULL : ti_dmsc_navss_event_bcdma(s, req->src_id,
                                                    req->ia_id, host,
                                                    req->src_index, &slot);
    if (bc) {
        ti_dmsc_rm_irq_bcdma(client, hdr, req, host, ia, bc, slot);
        return;
    }
    if (!ra && !u && ti_dmsc_no_oes_source(s, req->src_id)) {
        ti_dmsc_rm_irq_no_oes(client, hdr, req, host, ia);
        return;
    }
    if (!ra && !u) {
        ti_dmsc_log_unimp(s, hdr->type,
                          "event sources other than rings and UDMAPs");
        ti_dmsc_nak(client, hdr, "src_id is not a modelled event source");
        return;
    }
    /*
     * A UDMAP's events go where its ring accelerator's go (a choice). With
     * the SoC's event route (ti_k3_ringacc_has_route()) an event reaches
     * the INTA whose range holds its number, so any INTA holding
     * global_event is one the source reaches (TI's PDK maps both ring
     * accelerators' rings to the MCU INTA 331 on MCU1_0 and to 321
     * elsewhere: udma_soc.c Udma_initDrvHandle()); without it, only the
     * "inta" link.
     */
    src_ra = ra ?: u->ringacc;
    if (!src_ra ||
        (ti_k3_ringacc_has_route(src_ra) ?
         !ti_dmsc_inta_has_event(ia, req->global_event) :
         object_property_get_link(OBJECT(src_ra), "inta",
                                  &error_abort) != OBJECT(ia))) {
        /* HW-VERIFY(tisci): RM_IRQ_SET in the event-map form for a ring or UDMAP channel is ACKed for any INTA whose global event range holds global_event (main 321: 0-4607, MCU 331: 16384-17919), for either ring accelerator, and NAKed for an INTA whose range does not hold it; TI: not found in TISCI rm_irq; TI's PDK maps the MCU and main ring accelerators' rings to 331 on MCU1_0 and to 321 elsewhere (udma_soc.c devIdIa), TI Linux both to 321; check: from host 12 send the event map for a ring of the MCU ring accelerator (src_id 328) with ia_id 331 and a global event of 331's range, and with ia_id 321 and one of 321's: both ACKed means the model is right */
        ti_dmsc_nak(client, hdr, "ia_id is not an INTA the source's events "
                    "reach");
        return;
    }
    mon = ra && req->src_index >= TI_DMSC_RA_MON_SRC_IDX &&
          req->src_index < TI_DMSC_RA_EOES_SRC_IDX ?
          (int)(req->src_index - TI_DMSC_RA_MON_SRC_IDX) : -1;
    if (mon >= 0 && !ti_dmsc_rm_holds(s, req->src_id, TI_DMSC_RM_RA_MONITORS,
                                      host, mon)) {
        ti_dmsc_nak(client, hdr, "src_index is not one of the host's ring "
                    "monitors");
        return;
    }
    if (ra && mon < 0 &&
        !ti_dmsc_rm_holds_ring(s, req->src_id, host, req->src_index)) {
        ti_dmsc_nak(client, hdr, "src_index is not one of the host's rings");
        return;
    }
    if (u && !owned) {
        ti_dmsc_nak(client, hdr,
                    "src_index is not an event of the host's channels");
        return;
    }
    if (!ti_dmsc_rm_holds(s, req->ia_id, TI_DMSC_RM_IA_VINT, host,
                          req->vint)) {
        ti_dmsc_nak(client, hdr, "vint outside the host's VINTs");
        return;
    }
    if (!ti_dmsc_rm_holds(s, req->ia_id, TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT,
                          host, req->global_event)) {
        ti_dmsc_nak(client, hdr, "global_event outside the host's events");
        return;
    }
    if (req->vint_status_bit >= TI_K3_INTA_BITS_PER_VINT) {
        ti_dmsc_nak(client, hdr, "vint_status_bit past 63");
        return;
    }
    if (mon >= 0) {
        /* HW-VERIFY(tisci): RM_IRQ_SET/RELEASE in the event-map form for a ring accelerator's ring monitor event (src_index 1024 + monitor, the monitor in the host's RA_MONITORS range) is served: SET maps global_event to vint/bit in the INTA (NAKed if the event is already mapped), RELEASE unmaps it (NAKed if not mapped so); the event is written to the monitor's MON_CONTROL EVT (released: FFFFh) and raised by the monitor's function (hw/dma/ti-k3-ringacc.c); TI: PDK udma_event.c l.1118 adds TISCI_RINGACC0_MON_IRQ_SRC_IDX_START (1024, sciclient_fmwMsgParams.h) to the monitor number, TISCI J784S4 resasg RA_MONITORS 0-31; the firmware's check of a monitor source is not documented; check: on an EVM run TI's ETHFW (mcu2_0, host 35, ring monitor 13 of NAVSS0_RINGACC_0): it gets past its ring monitor event registration only if TIFS ACKs src_id 315 src_index 1037 */
        bool done;

        if (set) {
            done = ti_k3_inta_map_event(ia, req->global_event, req->vint,
                                        req->vint_status_bit) ||
                   (client->forward &&
                    ti_k3_inta_event_mapped(ia, req->global_event, req->vint,
                                            req->vint_status_bit));
        } else {
            done = ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                          req->vint_status_bit) ||
                   client->forward;
        }
        if (!done) {
            ti_dmsc_nak(client, hdr, set ? "INTA refused the event map" :
                        "event not mapped so");
            return;
        }
        /* the monitor's OES: MON_CONTROL EVT (TRM 10.2.4.2.5) */
        ti_k3_ringacc_mon_set_event(ra, mon, set ? req->global_event :
                                    TI_K3_EVENT_NONE);
        trace_dmsc_rm_irq_event(set ? "monitor set" : "monitor release",
                                req->src_id, req->src_index, req->ia_id,
                                req->vint, req->global_event,
                                req->vint_status_bit, host);
        ti_dmsc_rm_irq_enable(ia, req, set);
        resp = ti_dmsc_set_resp_flags(hdr, 0);
        ti_dmsc_client_respond(client, &resp, sizeof(resp));
        return;
    }
    cur = ra ? ti_k3_ringacc_get_event(ra, req->src_index) :
               ti_k3_udmap_get_event(u, req->src_index);
    /* HW-VERIFY(tisci): TIFS ACKs an RM_IRQ_SET (event-map form) the DM forwards on DM2TIFS notify_resp (thread 24) when the DM's own RM has already programmed the source's OES to global_event and/or the INTA map to vint/bit, and fills in what is missing; a forwarded RM_IRQ_RELEASE whose OES or map the DM already cleared is ACKed and the rest cleared; a different event on the source is still NAKed; TI: PDK 11.02.02.17 sciclient_direct.c l.565-606 ("RM messages processed by RM within DM on MCU R5F and Secure RM within TIFS on M3": the DM's Sciclient_ProcessRmMessage() first, the forward to TIFS only on its ACK); what TIFS's secure RM part does with a source already programmed is not documented; check: on an EVM run TI's PDK udma_memcpy_testapp_freertos_mcu1_0 (mcu1_0 the DM, ring events through the MCU INTA): it gets past Udma_eventRegister only if TIFS ACKs the forward */
    if (client->forward &&
        (cur == req->global_event || cur == TI_K3_EVENT_NONE)) {
        bool mapped = ti_k3_inta_event_mapped(ia, req->global_event,
                                              req->vint,
                                              req->vint_status_bit);

        if (set) {
            if (!mapped && !ti_k3_inta_map_event(ia, req->global_event,
                                                 req->vint,
                                                 req->vint_status_bit)) {
                ti_dmsc_nak(client, hdr, "INTA refused the event map");
                return;
            }
            if (cur == TI_K3_EVENT_NONE &&
                !(ra ? ti_k3_ringacc_set_event(ra, req->src_index,
                                               req->global_event) :
                  ti_k3_udmap_set_event(u, req->src_index,
                                        req->global_event))) {
                if (!mapped) {
                    ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                           req->vint_status_bit);
                }
                ti_dmsc_nak(client, hdr, "src_index past the rings");
                return;
            }
        } else {
            if (mapped) {
                ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                       req->vint_status_bit);
            }
            if (cur != TI_K3_EVENT_NONE) {
                if (ra) {
                    ti_k3_ringacc_set_event(ra, req->src_index,
                                            TI_K3_EVENT_NONE);
                } else {
                    ti_k3_udmap_set_event(u, req->src_index,
                                          TI_K3_EVENT_NONE);
                }
            }
        }
        trace_dmsc_rm_irq_event(set ? "forward set" : "forward release",
                                req->src_id, req->src_index, req->ia_id,
                                req->vint, req->global_event,
                                req->vint_status_bit, host);
        ti_dmsc_rm_irq_enable(ia, req, set);
        resp = ti_dmsc_set_resp_flags(hdr, 0);
        ti_dmsc_client_respond(client, &resp, sizeof(resp));
        return;
    }
    if (set) {
        if (cur != TI_K3_EVENT_NONE) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-dmsc: RM_IRQ_SET: %s %u of device %u "
                          "already sends global event %u, not mapping %u\n",
                          ra ? "ring" : "event index", req->src_index,
                          req->src_id, cur, req->global_event);
            ti_dmsc_nak(client, hdr, "source already has an event");
            return;
        }
        if (!ti_k3_inta_map_event(ia, req->global_event, req->vint,
                                  req->vint_status_bit)) {
            ti_dmsc_nak(client, hdr, "INTA refused the event map");
            return;
        }
        if (!(ra ? ti_k3_ringacc_set_event(ra, req->src_index,
                                           req->global_event) :
              ti_k3_udmap_set_event(u, req->src_index, req->global_event))) {
            ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                   req->vint_status_bit);
            ti_dmsc_nak(client, hdr, "src_index past the rings");
            return;
        }
    } else {
        if (cur != req->global_event) {
            ti_dmsc_nak(client, hdr, "source does not send global_event");
            return;
        }
        if (!ti_k3_inta_unmap_event(ia, req->global_event, req->vint,
                                    req->vint_status_bit)) {
            ti_dmsc_nak(client, hdr, "event not mapped so");
            return;
        }
        if (ra) {
            ti_k3_ringacc_set_event(ra, req->src_index, TI_K3_EVENT_NONE);
        } else {
            ti_k3_udmap_set_event(u, req->src_index, TI_K3_EVENT_NONE);
        }
    }
    ti_dmsc_rm_irq_enable(ia, req, set);
    resp = ti_dmsc_set_resp_flags(hdr, 0);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

/*
 * RM_IRQ_SET and RM_IRQ_RELEASE in the "OES Register Programming Only"
 * form (valid_params global_event alone; TISCI 12.02.03 rm/rm_irq.html:
 * "Useful for ... UDMAP trigger events and any other events that are not
 * translated to the interrupt domain"; the ring accelerator and UDMAP are
 * among the peripherals whose OES the firmware manages): the source's
 * event register gets global_event (SET) or is cleared (RELEASE), with no
 * INTA map. Checked as the event-map form: a linked ring accelerator's
 * ring or UDMAP event index of the host's, global_event in the host's
 * GLOBAL_EVENT_SEVT range of the INTA the source's events go to; SET of
 * a source that has an event and RELEASE of one that doesn't send
 * global_event NAK.
 */
/*
 * The OES-only form (valid_params 0x10) for a source whose OES the host
 * programs (NAVSS0_TIMERMGR_0/1): TI's RM validates global_event against
 * the host's resources of the range it falls in and writes nothing
 * (rm_irq.c irq_validate_global_event(), irq_program_oes_register(),
 * irq_clear_oes_register() with no OES handler). The model checks the
 * SEVT ranges of the INTAs it has; the MEVT, GEVT and DMA trigger ranges
 * of TI's irq_global_event_types are NAKed (a limit).
 */
static void ti_dmsc_rm_irq_oes_host_programmed(TIDmscClient *client,
                                               TISciMsgHdr *hdr,
                                               const struct TisciMsgManageIrqReq *req,
                                               uint8_t host)
{
    TIDmscState *s = client->dmsc;
    TISciMsgHdr resp;

    for (int i = 0; i < TI_DMSC_MAX_INTA; i++) {
        TIK3IntaState *ia = s->inta[i];

        if (!ia || !ti_dmsc_inta_has_event(ia, req->global_event)) {
            continue;
        }
        /* HW-VERIFY(tisci): an OES-only RM_IRQ_SET/RELEASE (valid_params 0x10) with src_id 317 or 318 is ACKed when global_event is one of the host's SEVT events of an INTA and changes nothing; TI: PDK 11.02.02.10 rm_pm_hal rm_irq.c irq_validate_global_event() then irq_program_oes_register()/irq_clear_oes_register(), which write no OES without a registered handler; check: on an EVM send RM_IRQ_SET valid_params 0x10, src 317, index 3, global_event 20480 from host 12 (MODSS_INTA_0 SEVT is HOST_ID_ALL in TI's rm-cfg): ACK, and OES_EVENTIDX_3 at 0x30F0000C still FFFFh */
        if (!ti_dmsc_rm_holds(s, object_property_get_uint(OBJECT(ia),
                                  "tisci-dev-id", &error_abort),
                              TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT, host,
                              req->global_event)) {
            break;
        }
        trace_dmsc_rm_irq_event(hdr->type == TISCI_MSG_RM_IRQ_SET ?
                                "host-programmed OES set" :
                                "host-programmed OES release",
                                req->src_id, req->src_index, 0, 0,
                                req->global_event, 0, host);
        resp = ti_dmsc_set_resp_flags(hdr, 0);
        ti_dmsc_client_respond(client, &resp, sizeof(resp));
        return;
    }
    ti_dmsc_nak(client, hdr, "global_event outside the host's events");
}

static void ti_dmsc_rm_irq_oes(TIDmscClient *client, TISciMsgHdr *hdr,
                               const struct TisciMsgManageIrqReq *req,
                               uint8_t host)
{
    TIDmscState *s = client->dmsc;
    bool set = hdr->type == TISCI_MSG_RM_IRQ_SET;
    TIK3RingaccState *ra = ti_dmsc_ringacc(s, req->src_id);
    TIK3UdmapState *u = NULL;
    Object *ia;
    bool owned = false;
    uint32_t cur;
    bool ok;

    if (!ra) {
        u = ti_dmsc_navss_event_udmap(s, req->src_id, host, req->src_index,
                                      &owned);
    }
    if (!ra && !u && ti_dmsc_no_oes_source(s, req->src_id)) {
        ti_dmsc_rm_irq_oes_host_programmed(client, hdr, req, host);
        return;
    }
    if (!ra && !u) {
        ti_dmsc_log_unimp(s, hdr->type, "OES of sources other than rings "
                          "and UDMAPs");
        ti_dmsc_nak(client, hdr, "src_id is not a modelled event source");
        return;
    }
    if ((ra && !ti_dmsc_rm_holds_ring(s, req->src_id, host,
                                      req->src_index)) || (u && !owned)) {
        ti_dmsc_nak(client, hdr, "src_index is not one of the host's");
        return;
    }
    ia = (ra ?: u->ringacc) ?
         object_property_get_link(OBJECT(ra ?: u->ringacc), "inta",
                                  &error_abort) : NULL;
    /*
     * A UDMAP source may also send a channel trigger of its own UDMAP
     * (TISCI rm_irq.html: the OES-only form is "Useful for ... UDMAP
     * trigger events"; TI's PDK Udma_chChain() sets a block-copy
     * channel's TR event to the chained channel's trigger, udma_ch.c
     * l.2080-2105, global_event = trigger offset 0xDC00 / 0xC000 + 2 ch).
     */
    /* HW-VERIFY(tisci): an OES-form RM_IRQ_SET (valid_params 0x10) of a UDMAP channel event may name a channel trigger of the same UDMAP as global_event (MCU 56320 + 2 tchan (+1), main 49152 + ...), ACKed if the triggered channel is the host's; TI: TISCI rm_irq.html names UDMAP trigger events as a use of the OES-only form, silent on the ownership check; PDK udma_ch.c Udma_chChain() l.2080-2105 sends it; check: on an EVM run TI's PDK udma_chaining_testapp_freertos_mcu1_0: it passes only if TIFS ACKs the trigger OES */
    if (!(u && ti_dmsc_navss_udmap_trigger(s, u, host, req->global_event)) &&
        (!ia || !ti_dmsc_rm_holds(s, object_property_get_uint(ia,
                                      "tisci-dev-id", &error_abort),
                                  TI_DMSC_RM_IA_GLOBAL_EVENT_SEVT, host,
                                  req->global_event))) {
        ti_dmsc_nak(client, hdr, "global_event outside the host's events");
        return;
    }
    cur = ra ? ti_k3_ringacc_get_event(ra, req->src_index) :
               ti_k3_udmap_get_event(u, req->src_index);
    /* A forward of what the DM's RM has already done (see the event form). */
    if (client->forward &&
        cur == (set ? req->global_event : TI_K3_EVENT_NONE)) {
        trace_dmsc_rm_irq_event(set ? "forward oes set" :
                                "forward oes release", req->src_id,
                                req->src_index, 0, 0, req->global_event, 0,
                                host);
        ti_dmsc_respond_hdr(client, hdr, set ? "RM_IRQ_SET" :
                            "RM_IRQ_RELEASE");
        return;
    }
    if (set ? cur != TI_K3_EVENT_NONE : cur != req->global_event) {
        ti_dmsc_nak(client, hdr, set ? "source already has an event" :
                    "source does not send global_event");
        return;
    }
    ok = ra ? ti_k3_ringacc_set_event(ra, req->src_index,
                                      set ? req->global_event :
                                      TI_K3_EVENT_NONE) :
              ti_k3_udmap_set_event(u, req->src_index,
                                    set ? req->global_event :
                                    TI_K3_EVENT_NONE);
    if (!ok) {
        ti_dmsc_nak(client, hdr, "src_index past the source's events");
        return;
    }
    trace_dmsc_rm_irq_event(set ? "oes set" : "oes release", req->src_id,
                            req->src_index, 0, 0, req->global_event, 0, host);
    ti_dmsc_respond_hdr(client, hdr, set ? "RM_IRQ_SET" : "RM_IRQ_RELEASE");
}

/*
 * RM_RING_CFG: ring index of the ring accelerator nav_id, which must be
 * linked and the ring one of the host's (subtypes 1-8). The fields
 * valid_params names are applied; a count, mode or size among them resets
 * the ring (Linux's reset is valid_params 0x4, the count alone; its
 * configure and free are 0x9f). Any subset of bits 0-7 is taken; other
 * bits, QM mode or an element size code past 6 get a NAK.
 */
static void ti_dmsc_handle_rm_ring_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                                       uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    const struct TisciMsgRmRingCfgReq *req =
        (const struct TisciMsgRmRingCfgReq *)words;
    TIK3RingCfg cfg;
    TIK3RingaccState *ra;
    TISciMsgHdr resp;

    trace_dmsc_handle_rm_ring_cfg(ti_dmsc_host_name(s, hdr->host),
                                  req->valid_params, req->nav_id, req->index,
                                  req->addr_hi, req->addr_lo, req->count,
                                  req->mode, req->size);
    if (!s->soc_data->rm) {
        ti_dmsc_rm_unimp(client, hdr);
        return;
    }
    if (req->valid_params & ~0xffU) {
        ti_dmsc_nak(client, hdr, "unknown valid_params bits");
        return;
    }
    ra = ti_dmsc_ringacc(s, req->nav_id);
    if (!ra && ti_dmsc_navss_bcdma_ring_cfg(client, hdr, req->valid_params,
                                            req->nav_id, req->index,
                                            req->addr_lo, req->addr_hi,
                                            req->count, req->mode,
                                            req->size, req->asel)) {
        return; /* the BCDMA CSI's own rings (ti-dmsc-navss.c) */
    }
    if (!ra) {
        ti_dmsc_nak(client, hdr, "nav_id is not a modelled ring accelerator");
        return;
    }
    if (!ti_dmsc_rm_holds_ring(s, req->nav_id, hdr->host, req->index)) {
        ti_dmsc_nak(client, hdr, "index is not one of the host's rings");
        return;
    }
    cfg = (TIK3RingCfg) {
        .valid = req->valid_params,
        .base = (uint64_t)req->addr_hi << 32 | req->addr_lo,
        .count = req->count,
        .mode = req->mode,
        .size = req->size,
        .order_id = req->order_id,
        .virtid = req->virtid,
        .asel = req->asel,
    };
    if (!ti_k3_ringacc_ring_cfg(ra, req->index, &cfg)) {
        ti_dmsc_nak(client, hdr, "ring accelerator refused the ring cfg");
        return;
    }
    resp = ti_dmsc_set_resp_flags(hdr, 0);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

/*
 * RM_IRQ_SET and RM_IRQ_RELEASE of a router's mux (valid_params dst_id
 * and dst_host_irq, optionally secondary_host): src_id and dst_id name
 * one router (TISCI rm_irq.html: "Both the src_id and the dst_id must be
 * the device ID of the IR being configured"), src_index is its input,
 * dst_host_irq its output, which must be in the host's IR_OUTPUT range.
 * SET routes the input to the output, RELEASE clears the enable of an
 * output routed so. The event-map form goes to ti_dmsc_rm_irq_event();
 * everything else (OES only, a route through INTA and router in one
 * message) gets a NAK.
 */
static void ti_dmsc_handle_rm_irq(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint16_t thread_id, const uint32_t *words,
                                  size_t nwords)
{
    TIDmscState *s = client->dmsc;
    const struct TisciMsgManageIrqReq *req =
        (const struct TisciMsgManageIrqReq *)words;
    const uint32_t router_params = TISCI_MSG_RM_IRQ_DST_ID_VALID |
                                   TISCI_MSG_RM_IRQ_DST_HOST_IRQ_VALID;
    bool set = hdr->type == TISCI_MSG_RM_IRQ_SET;
    TIK3IntrState *r;
    TISciMsgHdr resp;
    uint8_t host;
    bool ok;

    trace_dmsc_handle_rm_irq(ti_dmsc_message_name_from_id(hdr->type),
                             ti_dmsc_host_name(s, hdr->host),
                             req->valid_params, req->src_id,
                             req->src_index, req->dst_id,
                             req->dst_host_irq);
    if (!s->soc_data->rm) {
        ti_dmsc_rm_unimp(client, hdr);
        return;
    }
    host = (req->valid_params & TISCI_MSG_RM_IRQ_SECONDARY_HOST_VALID) ?
           req->secondary_host : hdr->host;
    if ((req->valid_params & ~TISCI_MSG_RM_IRQ_SECONDARY_HOST_VALID) ==
        TI_DMSC_RM_IRQ_EVENT_PARAMS) {
        ti_dmsc_rm_irq_event(client, hdr, req, host);
        return;
    }
    if ((req->valid_params & ~TISCI_MSG_RM_IRQ_SECONDARY_HOST_VALID) ==
        TISCI_MSG_RM_IRQ_GLOBAL_EVENT_VALID) {
        ti_dmsc_rm_irq_oes(client, hdr, req, host);
        return;
    }
    if ((req->valid_params & ~TISCI_MSG_RM_IRQ_SECONDARY_HOST_VALID) !=
        router_params) {
        /* TISCI rm_irq.html allows only these three combinations */
        ti_dmsc_log_unimp(s, hdr->type, "only router muxes, valid_params "
                          "0x3, INTA event maps, 0x3c, and OES, 0x10");
        ti_dmsc_nak(client, hdr, "valid_params other than a router mux or "
                    "an event map");
        return;
    }
    if (req->src_id != req->dst_id) {
        ti_dmsc_nak(client, hdr, "src_id and dst_id differ");
        return;
    }
    r = ti_dmsc_router(s, req->dst_id);
    if (!r) {
        ti_dmsc_nak(client, hdr, "dst_id is not a modelled router");
        return;
    }
    if (req->src_index >= r->num_inputs) {
        ti_dmsc_nak(client, hdr, "src_index past the router's inputs");
        return;
    }
    /*
     * IR_OUTPUT is subtype 0 of a router (TISCI resasg_types.html). The
     * host's own rows and the HOST_ID_ALL rows count: BOARDCFG_RM.html, "The
     * HOST_ID_ALL host ID can be used to assign a range of resources for use
     * by all host IDs". rm-cfg.yaml gives CMPEVENT_INTRTR0 (11) and
     * TIMESYNC_INTRTR0 (176) HOST_ID_ALL rows only, MAIN2MCU_LVL (173)
     * outputs 56-63 and PLS (174) 40-47 to HOST_ID_ALL.
     */
    if (!ti_dmsc_rm_holds(s, req->dst_id, 0, host, req->dst_host_irq)) {
        ti_dmsc_nak(client, hdr, "dst_host_irq outside the host's outputs");
        return;
    }
    /* HW-VERIFY(tisci): RM_IRQ_SET (0x1000) on a router output that is already routed from another input replaces the route and ACKs; RM_IRQ_RELEASE (0x1001) of an output not routed from src_index is NAKed; TI: not established in this pass (rm_irq describes the parameters; the model note says "real firmware likely refuses an output in use (inferred)"); check: from host 12 RM_IRQ_SET router 283 (src_id = dst_id = 283) input A to a free output of host 12's IR_OUTPUT range, then input B to the same output: ACK or NAK for the second; then RM_IRQ_RELEASE naming input A: ACK or NAK */
    ok = set ? ti_k3_intr_set_route(r, req->dst_host_irq, req->src_index) :
               ti_k3_intr_clear_route(r, req->dst_host_irq, req->src_index);
    /*
     * The DM (TI's PDK Sciclient on mcu1_0) clears a router output it owns
     * itself (MUXCNTL 0, measured: MCU NAVSS router 324 write 0x3c = 0
     * before the forward) and then forwards the RELEASE: a forwarded
     * release of an output already disabled is ACKed, as for the event
     * form (ti_dmsc_rm_irq_event()).
     */
    /* HW-VERIFY(tisci): TIFS ACKs an RM_IRQ_RELEASE (router form) the DM forwards on DM2TIFS notify_resp (thread 24) when the DM has already cleared the router output (MUXCNTL INT_ENABLE 0); TI: PDK 11.02.02.17 sciclient_direct.c l.565-606 (the DM's Sciclient_ProcessRmMessage() first, the forward to TIFS only on its ACK); what TIFS does with an output already released is not documented; check: on an EVM run TI's PDK udma_memcpy_testapp_freertos_mcu1_0 to its end: its Udma_deinit passes ("UDMA memcpy ... Passed") only if TIFS ACKs the forwarded release */
    if (!ok && !set && client->forward &&
        req->dst_host_irq < r->num_outputs &&
        !(r->muxcntl[req->dst_host_irq] & TI_K3_INTR_INT_ENABLE)) {
        ok = true;
    }
    if (!ok) {
        ti_dmsc_nak(client, hdr, set ? "router refused the route" :
                    "output not routed from src_index");
        return;
    }
    trace_dmsc_rm_irq_route(set ? "set" : "released", req->dst_id,
                            req->src_index, req->dst_host_irq, host);
    resp = ti_dmsc_set_resp_flags(hdr, 0);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

/*
 * The boardcfg_msmc part of a BOARD_CONFIG blob (TISCI 12.02.03
 * 3_boardcfg/BOARDCFG.html): rev (2 bytes), control (subheader 4 + 3),
 * secproxy (subheader 4 + 3), then msmc: subheader magic 0xA5C3, size 5,
 * msmc_cache_size (ti-u-boot 11.02.18 board/ti/j784s4/board-cfg.yaml
 * l.10-31; the blob is packed). The blob is read where TI's U-Boot points
 * (boardcfgp_low/high, ti_sci.h struct ti_sci_msg_board_config), in the
 * memory the sender sees (as for PROC_AUTH_BOOT, ti-dmsc-auth.c).
 */
#define TI_DMSC_BCFG_MSMC_OFF 16
#define TI_DMSC_BCFG_MSMC_MAGIC 0xA5C3

static void ti_dmsc_board_config_msmc(TIDmscClient *client,
                                      const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    AddressSpace *as = (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu)
                       ? &s->auth_as_mcu : &address_space_memory;
    MemTxAttrs attrs = { .secure = 1 };
    uint8_t m[5];
    uint64_t addr;
    uint16_t size;

    if (!s->soc_data->msmc_size || nwords < 5) {
        return;
    }
    addr = ((uint64_t)words[3] << 32) | words[2];
    size = words[4] & 0xffff;
    if (size < TI_DMSC_BCFG_MSMC_OFF + sizeof(m) ||
        address_space_read(as, addr + TI_DMSC_BCFG_MSMC_OFF, attrs, m,
                           sizeof(m)) != MEMTX_OK ||
        lduw_le_p(m) != TI_DMSC_BCFG_MSMC_MAGIC) {
        return;
    }
    if (m[4] > s->soc_data->msmc_cache_max) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: board config msmc_cache_size 0x%x above "
                      "0x%x, kept 0x%x\n", m[4],
                      s->soc_data->msmc_cache_max, s->msmc_cache_size);
        return;
    }
    s->msmc_cache_size = m[4];
    if (s->fwl_regs) {
        /* system firmware moves the communication memory's firewalls */
        ti_dmsc_fwl_apply_boot(s, false, true);
        ti_dmsc_fwl_notify(s, -1);
    }
}

/*
 * The boardcfg_dbg_cfg part of a BOARD_CONFIG blob, after msmc (offset
 * 21): subheader magic 0x020C, size 8, trace_dst_enables u16,
 * trace_src_enables u16 (ti-u-boot 11.02.18 board/ti/j784s4/board-cfg.yaml
 * l.32-37). Kept for GET_TRACE_CONFIG; the traces themselves are not
 * modelled.
 */
#define TI_DMSC_BCFG_DBG_OFF 21
#define TI_DMSC_BCFG_DBG_MAGIC 0x020C

static void ti_dmsc_board_config_dbg(TIDmscClient *client,
                                     const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    AddressSpace *as = (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu)
                       ? &s->auth_as_mcu : &address_space_memory;
    MemTxAttrs attrs = { .secure = 1 };
    uint8_t m[8];
    uint64_t addr;

    if (nwords < 5) {
        return;
    }
    addr = ((uint64_t)words[3] << 32) | words[2];
    if ((words[4] & 0xffff) < TI_DMSC_BCFG_DBG_OFF + sizeof(m) ||
        address_space_read(as, addr + TI_DMSC_BCFG_DBG_OFF, attrs, m,
                           sizeof(m)) != MEMTX_OK ||
        lduw_le_p(m) != TI_DMSC_BCFG_DBG_MAGIC) {
        return;
    }
    s->trace_dst_enables = lduw_le_p(&m[4]);
    s->trace_src_enables = lduw_le_p(&m[6]);
    if (s->trace_dst_enables || s->trace_src_enables) {
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: board config debug traces "
                      "dst 0x%x src 0x%x stored, no trace is produced\n",
                      s->trace_dst_enables, s->trace_src_enables);
    }
}

/*
 * TISCI 12.02.03 3_boardcfg/BOARDCFG.html: each substructure starts with
 * its subheader, magic and size, and "The exact value must be used in the
 * magic field ... or the boardcfg data will be rejected". The J784S4
 * blob (ti-u-boot 11.02.18 board/ti/j784s4/board-cfg.yaml): rev at 0,
 * control 0xC1D3 at 2, secproxy 0x1207 at 9, msmc 0xA5C3 at 16, debug
 * 0x020C at 21, 29 bytes. A blob that cannot be read whole, or with a
 * wrong magic, is rejected (NAK; nothing taken from it). SoCs without
 * MSMC (the AM64x data) are not checked.
 */
static bool ti_dmsc_board_config_valid(TIDmscClient *client,
                                       const uint32_t *words, size_t nwords)
{
    static const struct {
        uint8_t off;
        uint16_t magic;
    } sub[] = {
        { 2, 0xC1D3 }, { 9, 0x1207 }, { TI_DMSC_BCFG_MSMC_OFF,
                                         TI_DMSC_BCFG_MSMC_MAGIC },
        { TI_DMSC_BCFG_DBG_OFF, TI_DMSC_BCFG_DBG_MAGIC },
    };
    TIDmscState *s = client->dmsc;
    AddressSpace *as = (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu)
                       ? &s->auth_as_mcu : &address_space_memory;
    MemTxAttrs attrs = { .secure = 1 };
    uint8_t b[TI_DMSC_BCFG_DBG_OFF + 8];
    uint64_t addr;

    if (!s->soc_data->msmc_size) {
        return true;
    }
    if (nwords < 5 || (words[4] & 0xffff) < sizeof(b)) {
        return false;
    }
    addr = ((uint64_t)words[3] << 32) | words[2];
    if (address_space_read(as, addr, attrs, b, sizeof(b)) != MEMTX_OK) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(sub); i++) {
        if (lduw_le_p(&b[sub[i].off]) != sub[i].magic) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: BOARD_CONFIG: magic "
                          "0x%04x at offset %u, not 0x%04x: rejected\n",
                          lduw_le_p(&b[sub[i].off]), sub[i].off,
                          sub[i].magic);
            return false;
        }
    }
    return true;
}

/*
 * DM_VERSION 0x000f (TISCI 12.02.03 general/core.html l.869-960): "only
 * supported for devices having DM as a separate entity", QUERY_FW_CAPS
 * bit 8. Here the DMSC model stands in for the DM too; the answer is the
 * SoC's dm_version (TI's DM firmware's, see ti-dmsc-j784s4.c).
 */
static void ti_dmsc_dm_version(TIDmscClient *client, TISciMsgHdr *hdr,
                               uint16_t thread_id, const uint32_t *words,
                               size_t nwords)
{
    const TIDmscDmVersion *v = client->dmsc->soc_data->dm_version;
    struct {
        TISciMsgHdr hdr;
        uint16_t version;
        uint8_t sub_version;
        uint8_t patch_version;
        uint8_t abi_major;
        uint8_t abi_minor;
        char rm_pm_hal_version[12];
        char sci_server_version[26];
    } QEMU_PACKED resp = { .hdr = ti_dmsc_set_resp_flags(hdr, 0) };

    resp.version = cpu_to_le16(v->version);
    /* HW-VERIFY(tisci): DM_VERSION (0x000f) on a J784S4 with the DM of Processor SDK 11.02.02.05 answers ABI 3.0, version 0x000b, sub_version 2 and patch_version 15 with the strings v11.02.15 and PSDK.11.02.02.02; TI: TISCI 12.02.03 general/core DM_VERSION gives the layout only; ABI 3.0, 0x000b and patch_ver as the rm_pm_hal patch number are from a J784S4 SDK 11.02 U-Boot log on TI's E2E forum (DM ABI: 3.0 (firmware ver 0x000b 'PSDK.11.02.00.07--v11.02.07' patch_ver: 7)), the strings from the SDK's tispl DM image, sub_version 2 is read from v11.02; check: boot that SDK on the EVM and read the A72 SPL's DM ABI: console line: ABI 3.0, ver 0x000b and patch_ver 15 mean the model is right; sub_version is not printed and needs the raw reply (a TISCI trace or an added print in U-Boot's ti_sci.c) */
    resp.sub_version = v->sub_version;
    resp.patch_version = v->patch_version;
    resp.abi_major = v->abi_major;
    resp.abi_minor = v->abi_minor;
    pstrcpy(resp.rm_pm_hal_version, sizeof(resp.rm_pm_hal_version),
            v->rm_pm_hal_version);
    pstrcpy(resp.sci_server_version, sizeof(resp.sci_server_version),
            v->sci_server_version);
    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

/*
 * GET_TRACE_CONFIG 0x0021 (TISCI 12.02.03 general/core.html l.630-700,
 * tisci-rm-doc): "Retrieve debug trace configuration from TIFS"; the DM
 * firmware asks it. Answers the board configuration's trace_dst_enables
 * and trace_src_enables.
 */
static void ti_dmsc_get_trace_config(TIDmscClient *client, TISciMsgHdr *hdr,
                                     uint16_t thread_id,
                                     const uint32_t *words, size_t nwords)
{
    struct {
        TISciMsgHdr hdr;
        uint16_t dst;
        uint16_t src;
    } QEMU_PACKED resp = {
        .hdr = ti_dmsc_set_resp_flags(hdr, 0),
        .dst = cpu_to_le16(client->dmsc->trace_dst_enables),
        .src = cpu_to_le16(client->dmsc->trace_src_enables),
    };

    ti_dmsc_client_respond(client, &resp, sizeof(resp));
}

/*
 * BOARD_CONFIG messages carry SYSFW board-configuration blobs. This model
 * accepts them; of BOARD_CONFIG (0x000b) it takes msmc_cache_size and the
 * debug trace enables, the rest of the blobs is not consumed or stored.
 */
static void ti_dmsc_board_config_pm(TIDmscClient *client,
                                    const uint32_t *words, size_t nwords);

/*
 * BOARD_CONFIG_SECURITY (TISCI 3_boardcfg BOARDCFG_SEC) is taken by
 * ti-dmsc-otp.c (sec_bcfg_msg(): the processor access list into proc_acl,
 * the extended OTP access table, dkek_config).
 */
static void ti_dmsc_handle_board_config(TIDmscClient *client, TISciMsgHdr *hdr,
                                        uint16_t thread_id,
                                        const uint32_t *words, size_t nwords)
{
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    if (hdr->type == TISCI_MSG_BOARD_CONFIG &&
        !ti_dmsc_board_config_valid(client, words, nwords)) {
        ti_dmsc_nak(client, hdr, "board config substructure magic");
        return;
    }
    if (hdr->type == TISCI_MSG_BOARD_CONFIG) {
        ti_dmsc_board_config_msmc(client, words, nwords);
        ti_dmsc_board_config_dbg(client, words, nwords);
    }
    if (hdr->type == TISCI_MSG_BOARD_CONFIG_PM) {
        /*
         * TISCI 12.02.03 5_soc_doc/j784s4/pll_data: the PLLs are set to
         * their defaults when the PM board configuration is received,
         * the "No Reinit" outputs excepted (the SoC's hook).
         */
        if (client->dmsc->pm_bcfg_hook) {
            client->dmsc->pm_bcfg_hook(client->dmsc->pm_bcfg_opaque);
        }
        ti_dmsc_board_config_pm(client, words, nwords);
    }
    if (hdr->type == TISCI_MSG_BOARD_CONFIG_RM) {
        /* the blob is not read; RM requests are served from here on */
        client->dmsc->rm_bcfg_in = true;
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push BOARD_CONFIG response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * SET_CONFIG carries the A53 boot vector used later by SET_DEVICE. The
 * packed TISCI request puts bootvector_low at byte offset 9, so read it
 * with byte loads, not with a struct cast.
 */
static void ti_dmsc_handle_proc_set_config(TIDmscClient *client,
                                           TISciMsgHdr *hdr, uint16_t thread_id,
                                           const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    trace_dmsc_handle_proc_set_config(ti_dmsc_message_name_from_id(hdr->type),
                                      ti_dmsc_host_name(s, hdr->host));

    if (!ti_dmsc_proc_check(client, hdr, words)) {
        return;
    }
    if (nwords * sizeof(uint32_t) >= sizeof(TISciMsgHdr) + 9) {
        /*
         * Packed payload right after the 8-byte header: processor_id,
         * bootvector lo, hi, config_flags_1 set, clear.
         */
        const uint8_t *p = (const uint8_t *)words + sizeof(TISciMsgHdr);
        uint8_t proc_id = p[0];
        uint64_t bv = (uint64_t)(uint32_t)ldl_le_p(p + 1) |
                      ((uint64_t)(uint32_t)ldl_le_p(p + 5) << 32);
        bool flags = nwords * sizeof(uint32_t) >= sizeof(TISciMsgHdr) + 17;
        int core = ti_dmsc_proc_core(client, hdr, proc_id);
        int r5 = ti_dmsc_proc_r5(client, core, proc_id);
        int c7x = ti_dmsc_proc_c7x(client, proc_id);
        uint32_t set = flags ? ldl_le_p(p + 9) : 0;
        uint32_t clr = flags ? ldl_le_p(p + 13) : 0;

        /*
         * security/PROC_BOOT.html "Generic Processor Flags":
         * GEN_IGN_BOOTVECTOR, bit 28, "Valid only for config_flags_1_clear
         * Flag indicating that SYSFW should not use the bootvector_lo and
         * bootvector_hi fields" (TI U-Boot ti_k3_r5f_rproc.c configures
         * with it and boot vector 0): the processor keeps its vector.
         */
        if (clr & TI_DMSC_CFG_GEN_IGN_BOOTVECTOR) {
            clr &= ~TI_DMSC_CFG_GEN_IGN_BOOTVECTOR;
            bv = core >= 0 ? ti_dmsc_core_bootvector(s, core) :
                 r5 >= 0 ? ti_dmsc_r5_bootvector(s, r5) :
                 c7x >= 0 ? ti_dmsc_c7x_bootvector(s, c7x) : bv;
        }
        if (core >= 0 &&
            !ti_dmsc_core_set_config(s, core, hdr->host, bv, set, clr)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        /*
         * TISCI security/PROC_BOOT.html SET_CONFIG: the R5F vector table
         * address has bits 6:0 zero, and the message fails when
         * bootvector_lo has any of them set.
         */
        if (r5 >= 0 && (bv & 0x7f)) {
            ti_dmsc_nak(client, hdr, "R5F boot vector bits 6:0 not 0");
            return;
        }
        if (r5 >= 0 &&
            !ti_dmsc_r5_set_config(s, r5, hdr->host, bv, set, clr)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
        if (c7x >= 0 &&
            !ti_dmsc_c7x_set_config(s, c7x, hdr->host, bv, set, clr)) {
            ti_dmsc_nak(client, hdr, "processor access refused");
            return;
        }
    }

    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push SET_CONFIG response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * Firewalls (TRM SPRUJ52E 3.2.4; TISCI 12.02.03 security/firewall_api):
 * the DMSC holds each region's CBASS_FW registers, CONTROL, PERMISSION_0-2,
 * START_ADDRESS_L/H, END_ADDRESS_L/H, for every Firewall ID of the SoC's
 * appendix sheets (soc_data->fwls). Reset: the register workbook's reset
 * values (CONTROL, PERMISSION_n 0h; START/END_ADDRESS 0h/FFFh or the
 * protected block's range where the workbook gives one: soc_data->
 * fwl_resets), then system firmware's boot configuration (TISCI 12.02.03
 * J784S4 "Firewall Descriptions": soc_data->fwl_boot, with each region's
 * owner; CONTROL and the slots as TI PDK's safety-checker dump of the
 * registers after boot has them where it has them, scripts/ti-dmsc-gen-
 * fwl.py), then the RM board configuration's grants of NAVSS channels
 * to the hosts assigned them (ti_dmsc_fwl_rm_grants()). Field access from
 * the same sheet:
 * CONTROL ENABLE 3:0, LOCK 4 (R/W1TS), BACKGROUND 8, CACHE_MODE 9;
 * PERMISSION PRIV_ID 23:16 and the 16 permission bits; START_ADDRESS_L
 * 31:12 (LSB 11:0 read 0), END_ADDRESS_L 31:12 (LSB 11:0 read FFFh), the
 * _H words 15:0. Owners (TISCI "Background Information": "Only a owner
 * of a firewall can Configure ... Query ... Transfer"): a host may SET,
 * GET or CHANGE_OWNER a region with no owner or one it owns. Enforcement
 * and the exception loggers: hw/arm/ti-j784s4-fwl.c, told of every change
 * through fwl_notify.
 */
#define TI_DMSC_FWL_CONTROL_MASK 0x31fU
/* a channel's CONTROL: no BACKGROUND, bits 8:5 reserved (workbook CH_i_CONTROL) */
#define TI_DMSC_FWL_CH_CONTROL_MASK 0x21fU
#define TI_DMSC_FWL_CTL_MASK(kind) \
    ((kind) == TI_DMSC_FWL_CHANNEL ? TI_DMSC_FWL_CH_CONTROL_MASK : \
                                     TI_DMSC_FWL_CONTROL_MASK)
#define TI_DMSC_FWL_CONTROL_LOCK 0x10U
#define TI_DMSC_FWL_PERM_MASK    0xffffffU

static int ti_dmsc_fwl_find(TIDmscState *s, uint16_t fwl_id)
{
    const TIDmscFwl *f = s->soc_data->fwls;
    int lo = 0, hi = (int)s->soc_data->num_fwls - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (f[mid].id == fwl_id) {
            return mid;
        }
        if (f[mid].id < fwl_id) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

/* Region index into fwl_regs/fwl_owner, or -1 with *why set. */
static int ti_dmsc_fwl_region(TIDmscState *s, uint16_t fwl_id,
                              uint16_t region, const char **why)
{
    int i;

    if (!s->soc_data->fwls) {
        *why = NULL;
        return -1;
    }
    i = ti_dmsc_fwl_find(s, fwl_id);
    if (i < 0) {
        *why = "no such firewall ID in the TRM appendix";
        return -1;
    }
    if (region >= s->soc_data->fwls[i].regions) {
        *why = "region beyond the firewall's region count";
        return -1;
    }
    return s->fwl_first[i] + region;
}

static void ti_dmsc_fwl_notify(TIDmscState *s, int fwl)
{
    if (s->fwl_notify) {
        s->fwl_notify(s->fwl_notify_opaque, fwl);
    }
}

/* One firewall back to the workbook's resets, no owner. */
static void ti_dmsc_fwl_reset_one(TIDmscState *s, int f)
{
    const TIDmscSocData *d = s->soc_data;
    uint32_t r, first = s->fwl_first[f];

    memset(&s->fwl_regs[first * TI_DMSC_FWL_WORDS], 0,
           d->fwls[f].regions * TI_DMSC_FWL_WORDS * sizeof(uint32_t));
    memset(&s->fwl_owner[first], TI_DMSC_FWL_NO_OWNER, d->fwls[f].regions);
    for (r = 0; r < d->fwls[f].regions; r++) {
        s->fwl_regs[(first + r) * TI_DMSC_FWL_WORDS + 6] = 0xfff;
    }
    for (r = 0; r < d->num_fwl_resets; r++) {
        const TIDmscFwlReset *e = &d->fwl_resets[r];
        uint32_t *w;

        if (e->id != d->fwls[f].id || e->region >= d->fwls[f].regions) {
            continue;
        }
        w = &s->fwl_regs[(first + e->region) * TI_DMSC_FWL_WORDS];
        w[4] = e->start_l & ~0xfffU;
        w[5] = e->start_h & 0xffff;
        w[6] = e->end_l | 0xfff;
        w[7] = e->end_h & 0xffff;
    }
}

/* MSMC communication memory: the 64 KB above QUERY_MSMC's end. */
static void ti_dmsc_msmc_comm(TIDmscState *s, uint64_t *lo, uint64_t *hi)
{
    const TIDmscSocData *d = s->soc_data;
    uint64_t cache = (uint64_t)s->msmc_cache_size * d->msmc_cache_unit;

    *lo = d->msmc_base + d->msmc_size - cache - 0x10000;
    *hi = *lo + 0x10000 - 1;
}

/*
 * System firmware's boot configuration of the firewalls (all, or the MAIN
 * devgrp's for INIT_FWL_DEVGRP; msmc_only: the MSMC communication
 * regions only, after a board config moved them); none with fwl-boot off.
 */
static void ti_dmsc_fwl_apply_boot(TIDmscState *s, bool main_only,
                                   bool msmc_only)
{
    const TIDmscSocData *d = s->soc_data;
    uint32_t i, r;

    if (!s->fwl_boot) {
        return;                 /* the workbook's resets stay */
    }
    for (i = 0; i < d->num_fwl_boot + d->num_fwl_boot_extra; i++) {
        const TIDmscFwlBoot *e = i < d->num_fwl_boot ? &d->fwl_boot[i] :
                                 &d->fwl_boot_extra[i - d->num_fwl_boot];
        int f = ti_dmsc_fwl_find(s, e->id);
        uint64_t lo = e->start, hi = e->end;
        bool msmc;

        if (f < 0) {
            continue;
        }
        msmc = d->fwls[f].kind != TI_DMSC_FWL_CHANNEL && !lo && !hi;
        if ((main_only && !e->main) || (msmc_only && !msmc)) {
            continue;
        }
        if (msmc) {
            ti_dmsc_msmc_comm(s, &lo, &hi);
        }
        for (r = e->first; r <= e->last && r < d->fwls[f].regions; r++) {
            uint32_t *w = &s->fwl_regs[(s->fwl_first[f] + r) *
                                       TI_DMSC_FWL_WORDS];

            w[0] = e->control & TI_DMSC_FWL_CTL_MASK(d->fwls[f].kind);
            for (int k = 0; k < 3; k++) {
                w[1 + k] = k < d->fwls[f].slots ? e->perm[k] : 0;
            }
            if (d->fwls[f].kind != TI_DMSC_FWL_CHANNEL) {
                w[4] = (uint32_t)lo & ~0xfffU;
                w[5] = (lo >> 32) & 0xffff;
                w[6] = (uint32_t)hi | 0xfff;
                w[7] = (hi >> 32) & 0xffff;
            }
            s->fwl_owner[s->fwl_first[f] + r] = e->owner;
        }
    }
    if (!msmc_only) {
        ti_dmsc_fwl_rm_grants(s, main_only);
    }
}

/*
 * One slot of an RM grant: the host's Priv-ID with read, write and debug
 * for the contexts the host is (HOST_ID_ALL: the wild card, every
 * context); 0 for a host the priv-id list lacks.
 * HW-VERIFY(bus): an RM-granted NAVSS channel slot is the host's Priv-ID
 * with read, write and debug (no cacheable bit) in the host's own contexts
 * only, CONTROL 0xA; TI: TISCI BOARDCFG_RM "firewalls are configured to
 * allow host IDs access" (no bits given), the only TI dump of RM-programmed
 * channels (PDK safety_checkers_regcfg.h, INTA 4320/6208 channels 0-1)
 * shows TIFS's slot as 0xCABBBB (rwd); check: on an EVM booted with TI's
 * rm-cfg, TISCI_MSG_GET_FWL_REGION (0x9001) of firewall 4368 channel 4
 * (tchan 4, host 12): expect CONTROL 0xA, PERMISSION_0 0x010B00.
 */
static uint32_t ti_dmsc_fwl_grant_slot(const TIDmscSocData *d, uint8_t host)
{
    if (host == TI_DMSC_RM_HOST_ID_ALL) {
        return 0xc3bbbbU;
    }
    for (uint32_t i = 0; i < d->num_fwl_hosts; i++) {
        if (d->fwl_hosts[i].host == host) {
            return (uint32_t)d->fwl_hosts[i].privid << 16 |
                   (d->fwl_hosts[i].ctx & 0xbbbbU);
        }
    }
    return 0;
}

/* Channel @ch of firewall index @f: granted to @hosts, or TIFS's alone. */
static void ti_dmsc_fwl_rm_set(TIDmscState *s, int f, uint32_t ch,
                               const uint8_t *hosts, int n)
{
    const TIDmscSocData *d = s->soc_data;
    uint32_t *w;
    int k, j = 0;

    if (ch >= d->fwls[f].regions) {
        return;
    }
    w = &s->fwl_regs[(s->fwl_first[f] + ch) * TI_DMSC_FWL_WORDS];
    w[0] = 0xa;
    w[1] = w[2] = w[3] = 0;
    if (n == 0) {
        /* TIFS's slot alone, as TI's dump shows INTA 4320/6208 ch 0-1 */
        w[1] = 0xcabbbbU;
        w[2] = w[3] = 0xc30000U;
    }
    for (k = 0; k < n && j < d->fwls[f].slots && j < 3; k++) {
        uint32_t p = ti_dmsc_fwl_grant_slot(d, hosts[k]);

        if (p) {
            w[1 + j++] = p;
        }
    }
    for (k = d->fwls[f].slots; k < 3; k++) {
        w[1 + k] = 0;
    }
    s->fwl_owner[s->fwl_first[f] + ch] = TI_DMSC_FWL_OWNER_RM;
}

/*
 * The RM board configuration's grants (TISCI 12.02.03 BOARDCFG_RM,
 * resource assignment: "At DMSC init, firewalls are configured to allow
 * host IDs access to all resource ranges they've been assigned";
 * "Resource firewalls allow up to two unique hosts to access a resource";
 * HOST_ID_ALL: "the firewall is configured to allow all hosts to access a
 * resource"; rm_udmap/rm_ra: the host "is granted access to the ...
 * real-time registers via the SoC channelized firewalls based on the RM
 * board configuration"). The resources' channels: soc_data->fwl_rm_maps;
 * who holds them: the SoC's RM table (soc_data->rm, TI's rm-cfg.yaml for
 * the hosts QEMU runs: a resource of another host keeps the boot
 * configuration, e.g. 4368's "tifs,r", which blocks a host QEMU doesn't
 * run anyway). Proxies are granted at RM_PROXY_CFG
 * (ti_dmsc_fwl_rm_grant_at_cfg), as TISCI rm_proxy says.
 * HW-VERIFY(bus): the RM grants of UDMAP channels, rings and INTA VINTs
 * are in the channel firewalls from boot, before any channel, ring or
 * interrupt configuration message; TI: BOARDCFG_RM "At DMSC init"; the
 * PDK DM code calls the secure RM's channel firewall setup at TX_CH_CFG,
 * RING_CFG and VINT mapping (rm_udmap.c l.4320-4332, rm_ra.c l.1373,
 * rm_ia.c l.795-812) but only with CONFIG_RM_LOCAL_SUBSYSTEM_REQUESTS,
 * which the J784S4 build leaves unset (rm_pm_hal_build.mk l.29), and the
 * PDK dump after SBL boot keeps 4656 channel 0 (HOST_ID_ALL's in TI's
 * rm-cfg) at the boot "block_everyone,r"; check: on an EVM, before Linux
 * configures any DMA channel (U-Boot prompt), TISCI_MSG_GET_FWL_REGION of
 * firewall 4368 channel 27 (tchan 27, host 12): granted means PERMISSION_0
 * has Priv-ID 1, else 0xCA2222.
 * HW-VERIFY(bus): an INTA VINT (4320, 6208 channels 0-255) no host is
 * assigned holds TIFS's slot alone (0xCABBBB, 0xC30000, 0xC30000); TI:
 * PDK safety_checkers_regcfg.h shows it for channels 0-1 only (TISCI gives
 * 4320 channel 0 "block_everyone,r" and 6208 "tifs,rwcd"); check: on an EVM
 * TISCI_MSG_GET_FWL_REGION of firewall 4320 channel 40.
 */
static void ti_dmsc_fwl_rm_grants(TIDmscState *s, bool main_only)
{
    const TIDmscSocData *d = s->soc_data;

    for (uint32_t i = 0; i < d->num_fwl_rm_maps; i++) {
        const TIDmscFwlRmMap *m = &d->fwl_rm_maps[i];
        int f = ti_dmsc_fwl_find(s, m->fwl);

        if (f < 0 || (main_only && !d->fwls[f].main) ||
            (m->flags & TI_DMSC_FWL_RM_AT_CFG)) {
            continue;
        }
        for (uint32_t idx = m->first; idx <= m->last; idx++) {
            uint8_t hosts[3];
            int n = ti_dmsc_rm_table_holders(d->rm, m->type, idx, hosts, 3);

            if (n || (m->flags & TI_DMSC_FWL_RM_DMSC_ONLY)) {
                ti_dmsc_fwl_rm_set(s, f, m->ch_start + idx, hosts, n);
            }
        }
    }
}

void ti_dmsc_fwl_rm_grant_at_cfg(TIDmscState *s, uint16_t type,
                                 uint32_t index)
{
    const TIDmscSocData *d = s->soc_data;

    if (!s->fwl_regs) {
        return;
    }
    for (uint32_t i = 0; i < d->num_fwl_rm_maps; i++) {
        const TIDmscFwlRmMap *m = &d->fwl_rm_maps[i];
        uint8_t hosts[3];
        int f, n;

        if (m->type != type || !(m->flags & TI_DMSC_FWL_RM_AT_CFG) ||
            index < m->first || index > m->last) {
            continue;
        }
        f = ti_dmsc_fwl_find(s, m->fwl);
        n = ti_dmsc_rm_table_holders(d->rm, type, index, hosts, 3);
        if (f >= 0 && n) {
            ti_dmsc_fwl_rm_set(s, f, m->ch_start + index, hosts, n);
            ti_dmsc_fwl_notify(s, f);
        }
    }
}

static void ti_dmsc_fwl_reset(TIDmscState *s)
{
    if (!s->fwl_regs) {
        return;
    }
    for (uint32_t f = 0; f < s->soc_data->num_fwls; f++) {
        ti_dmsc_fwl_reset_one(s, f);
    }
    s->fwl_ctrl_read = false;
    s->fwl_exceptions = 0;
    ti_dmsc_fwl_apply_boot(s, false, false);
    ti_dmsc_fwl_notify(s, -1);
}

/*
 * The module reset of the subsystem that holds firewalls @lo..@hi (IDs):
 * each back to the workbook's resets with no owner, as
 * ti_dmsc_fwl_reset_one() leaves it; system firmware's boot configuration
 * is not put back (no firmware runs at a module reset).
 */
void ti_dmsc_fwl_module_reset(TIDmscState *s, uint16_t lo, uint16_t hi)
{
    if (!s->fwl_regs) {
        return;
    }
    for (uint32_t f = 0; f < s->soc_data->num_fwls; f++) {
        uint16_t id = s->soc_data->fwls[f].id;

        if (id >= lo && id <= hi) {
            ti_dmsc_fwl_reset_one(s, f);
            ti_dmsc_fwl_notify(s, f);
        }
    }
}

/* TISCI: only the owner, or anyone when the region has none. */
/* HW-VERIFY(tisci): FWL_SET, FWL_GET and FWL_CHANGE_OWNER (0x9000-0x9002) are accepted from any host for a region with no owner (RM-owned on the J784S4 firewalls page, or a firewall of the TRM appendix the page leaves out) and otherwise only from its owner (TIFS or HSM per the page, or the host a CHANGE_OWNER named); a firewall ID not in the TRM appendix is NAKed; TI: security/firewall_api: "Only a owner of a firewall can Configure ... Query ... Transfer"; who may take a firewall that no one owns, and what an unlisted id does, is the model's reading; check: from host 12 FWL_GET (0x9001) of firewall 104 region 0 (TIFS's: the model NAKs) and of a firewall id the page does not list that U-Boot programs (e.g. 1196, OP-TEE's): ACK or NAK */
static bool ti_dmsc_fwl_owner_ok(TIDmscState *s, int idx, uint8_t host)
{
    return s->fwl_owner[idx] == TI_DMSC_FWL_NO_OWNER ||
           s->fwl_owner[idx] == host;
}

int ti_dmsc_fwl_index(TIDmscState *s, uint16_t fwl_id)
{
    return s->soc_data->fwls ? ti_dmsc_fwl_find(s, fwl_id) : -1;
}

/* words: 0 CONTROL, 1-3 PERMISSION_0-2, 4/5 START_L/H, 6/7 END_L/H */
/*
 * HW-VERIFY(bus): a channel's +0x10..+0x1C (no START/END_ADDRESS words in a
 * channelized firewall) read 0 and ignore writes; TI: the workbook has
 * CH_i_CONTROL and CH_i_PERMISSION_0-2 only, TRM 3.2.4.2.2 silent; PDK's
 * after-boot dump (safety_checkers_regcfg.h) reads 0 there; check: on an
 * EVM after TISCI 0x902C, read 0x45438010 (4320 channel 0 +0x10), write
 * 0x12345000 there and read it again.
 */
uint32_t ti_dmsc_fwl_reg_read(TIDmscState *s, int fwl, uint32_t region,
                              unsigned word)
{
    const TIDmscFwl *f = &s->soc_data->fwls[fwl];

    if (region >= f->regions || word >= TI_DMSC_FWL_WORDS ||
        (word >= 1 && word <= 3 && word > f->slots) ||
        (f->kind == TI_DMSC_FWL_CHANNEL && word >= 4)) {
        return 0;
    }
    return s->fwl_regs[(s->fwl_first[fwl] + region) * TI_DMSC_FWL_WORDS +
                       word];
}

void ti_dmsc_fwl_reg_write(TIDmscState *s, int fwl, uint32_t region,
                           unsigned word, uint32_t val)
{
    const TIDmscFwl *f = &s->soc_data->fwls[fwl];
    uint32_t *w;

    if (region >= f->regions || word >= TI_DMSC_FWL_WORDS ||
        (word >= 1 && word <= 3 && word > f->slots) ||
        (f->kind == TI_DMSC_FWL_CHANNEL && word >= 4)) {
        return;
    }
    w = &s->fwl_regs[(s->fwl_first[fwl] + region) * TI_DMSC_FWL_WORDS];
    if (w[0] & TI_DMSC_FWL_CONTROL_LOCK) {
        return;     /* "the region configuration cannot be changed at all" */
    }
    switch (word) {
    case 0:
        w[0] = val & TI_DMSC_FWL_CTL_MASK(f->kind);
        break;
    case 1 ... 3:
        w[word] = val & TI_DMSC_FWL_PERM_MASK;
        break;
    case 4:
        w[4] = val & ~0xfffU;
        break;
    case 6:
        w[6] = val | 0xfff;
        break;
    default:
        w[word] = val & 0xffff;
        break;
    }
    ti_dmsc_fwl_notify(s, fwl);
}

static void ti_dmsc_fwl_alloc(TIDmscState *s)
{
    const TIDmscSocData *d = s->soc_data;
    uint32_t i, n = 0;

    if (!d->fwls) {
        return;
    }
    s->fwl_first = g_new0(uint32_t, d->num_fwls);
    for (i = 0; i < d->num_fwls; i++) {
        assert(i == 0 || d->fwls[i].id > d->fwls[i - 1].id);
        s->fwl_first[i] = n;
        n += d->fwls[i].regions;
    }
    s->fwl_num_regions = n;
    s->fwl_num_words = n * TI_DMSC_FWL_WORDS;
    s->fwl_regs = g_new0(uint32_t, s->fwl_num_words);
    s->fwl_owner = g_new0(uint8_t, n);
    ti_dmsc_fwl_reset(s);
}

/*
 * FWL_SET (TISCI_MSG_SET_FWL_REGION): stores the region's registers.
 * NAK: an ID not in the SoC's firewall sheets, a region past its count,
 * an address above 44 bits (the TISCI page: "The address is restricted to
 * 44-bit; otherwise, it returns failure"), a region whose LOCK is set (TRM
 * 3.2.4.2.1: "the region configuration cannot be changed at all"). Only
 * the firewall's Priv-ID slots are stored (n_permission_regs past them is
 * ignored); a channelized firewall has no address registers. NAK too for
 * a host that does not own the region (above).
 */
static void ti_dmsc_handle_fwl_set(TIDmscClient *client, TISciMsgHdr *hdr,
                                   uint16_t thread_id, const uint32_t *words,
                                   size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqFwlSetFirewallRegion *req =
        (struct TisciMsgReqFwlSetFirewallRegion *)words;
    const char *why = NULL;
    uint32_t *r;
    int idx, f, k;

    trace_dmsc_handle_fwl_set(ti_dmsc_message_name_from_id(hdr->type),
                              ti_dmsc_host_name(s, hdr->host),
                              req->fwl_id,
                              req->region);
    idx = ti_dmsc_fwl_region(s, req->fwl_id, req->region, &why);
    if (idx < 0) {
        ti_dmsc_answer(client, hdr, why);
        return;
    }
    f = ti_dmsc_fwl_find(s, req->fwl_id);
    r = &s->fwl_regs[idx * TI_DMSC_FWL_WORDS];
    if (!ti_dmsc_fwl_owner_ok(s, idx, hdr->host)) {
        ti_dmsc_answer(client, hdr, "host is not the firewall's owner");
        return;
    }
    if (r[0] & TI_DMSC_FWL_CONTROL_LOCK) {
        ti_dmsc_answer(client, hdr, "firewall region locked");
        return;
    }
    if (s->soc_data->fwls[f].kind != TI_DMSC_FWL_CHANNEL &&
        ((req->start_address | req->end_address) >> 44)) {
        ti_dmsc_answer(client, hdr, "address above 44 bits");
        return;
    }
    r[0] = req->control &
           TI_DMSC_FWL_CTL_MASK(s->soc_data->fwls[f].kind);
    for (k = 0; k < s->soc_data->fwls[f].slots &&
                k < (int)MIN(req->n_permission_regs, FWL_MAX_PRIVID_SLOTS);
         k++) {
        r[1 + k] = req->permissions[k] & TI_DMSC_FWL_PERM_MASK;
    }
    if (s->soc_data->fwls[f].kind != TI_DMSC_FWL_CHANNEL) {
        r[4] = (uint32_t)req->start_address & ~0xfffU;
        r[5] = (req->start_address >> 32) & 0xffff;
        r[6] = ((uint32_t)req->end_address & ~0xfffU) | 0xfff;
        r[7] = (req->end_address >> 32) & 0xffff;
    }
    ti_dmsc_fwl_notify(s, f);
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * FWL_GET (TISCI_MSG_GET_FWL_REGION): the region's stored registers, as
 * read (START_ADDRESS_LSB 0, END_ADDRESS_LSB FFFh); n_permission_regs is
 * "overwritten with number of priv-id slots" (TISCI page) and only those
 * PERMISSION words are filled; a channelized firewall answers its
 * addresses 0 ("not applicable"). NAK as FWL_SET for an ID or region.
 */
static void ti_dmsc_handle_fwl_get(TIDmscClient *client, TISciMsgHdr *hdr,
                                   uint16_t thread_id, const uint32_t *words,
                                   size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqFwlGetFirewallRegion *req =
        (struct TisciMsgReqFwlGetFirewallRegion *)words;
    struct TisciMsgRespFwlGetFirewallRegion resp = {0};
    const char *why = NULL;
    const uint32_t *r;
    int idx, f, k;

    resp.hdr = *hdr;
    resp.fwl_id = req->fwl_id;
    resp.region = req->region;

    trace_dmsc_handle_fwl_get(ti_dmsc_message_name_from_id(hdr->type),
                              ti_dmsc_host_name(s, hdr->host),
                              req->fwl_id,
                              req->region);
    idx = ti_dmsc_fwl_region(s, req->fwl_id, req->region, &why);
    if (idx < 0 && why) {
        ti_dmsc_answer(client, hdr, why);
        return;
    }
    if (idx >= 0 && !ti_dmsc_fwl_owner_ok(s, idx, hdr->host)) {
        ti_dmsc_answer(client, hdr, "host is not the firewall's owner");
        return;
    }
    if (idx >= 0) {
        f = ti_dmsc_fwl_find(s, req->fwl_id);
        r = &s->fwl_regs[idx * TI_DMSC_FWL_WORDS];
        resp.n_permission_regs = s->soc_data->fwls[f].slots;
        resp.control = r[0];
        for (k = 0; k < s->soc_data->fwls[f].slots; k++) {
            resp.permissions[k] = r[1 + k];
        }
        if (s->soc_data->fwls[f].kind != TI_DMSC_FWL_CHANNEL) {
            resp.start_address = ((uint64_t)r[5] << 32) | r[4];
            resp.end_address = ((uint64_t)r[7] << 32) | r[6];
        }
    }
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

/*
 * FWL_CHANGE_OWNER (TISCI_MSG_CHANGE_FWL_OWNER): records owner_index for
 * the region and echoes the IDs; owner_privid and owner_permission_bits
 * are 0 ("This field is currently initialized to zero by DMSC", TISCI
 * page). NAK: owner_index not a host of the SoC's TISCI host list, a host
 * that does not own the region (TISCI: only the owner may "Transfer the
 * firewall ownership"), or an ID or region as FWL_SET. A region's LOCK
 * does not stop it (LOCK freezes the region's registers, TRM 3.2.4.2.1;
 * the owner is system firmware's record, no register).
 */
/* HW-VERIFY(tisci): FWL_CHANGE_OWNER (0x9002) of a region whose CONTROL LOCK is set is ACKed and moves the ownership (the region's registers stay as locked); TI: TRM 3.2.4.2.1 "If the LOCK bit is set the region configuration cannot be changed at all", TISCI firewall_api silent on ownership of a locked region; check: on an EVM from host 12 TISCI_MSG_SET_FWL_REGION of firewall 4161 region 0 with CONTROL 0x1A, then TISCI_MSG_CHANGE_FWL_OWNER of 4161 region 0 to owner_index 10: ACK or NAK, then GET_FWL_REGION from host 10 */
static void ti_dmsc_handle_fwl_change_owner(TIDmscClient *client,
                                            TISciMsgHdr *hdr,
                                            uint16_t thread_id,
                                            const uint32_t *words,
                                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqFwlChangeOwnerInfo *req =
        (struct TisciMsgReqFwlChangeOwnerInfo *)words;
    struct TisciMsgRespFwlChangeOwnerInfo resp = {0};
    const char *why = NULL;
    int idx;

    resp.hdr = *hdr;
    resp.fwl_id = req->fwl_id;
    resp.region = req->region;
    resp.owner_index = req->owner_index;

    trace_dmsc_handle_fwl_change_owner(ti_dmsc_message_name_from_id(hdr->type),
                                       ti_dmsc_host_name(s, hdr->host),
                                       req->fwl_id, req->region,
                                       req->owner_index);
    idx = ti_dmsc_fwl_region(s, req->fwl_id, req->region, &why);
    if (idx < 0 && why) {
        ti_dmsc_answer(client, hdr, why);
        return;
    }
    if (idx >= 0) {
        if (s->soc_data->hosts &&
            !ti_dmsc_soc_host(s->soc_data, req->owner_index)) {
            ti_dmsc_answer(client, hdr, "owner_index is no TISCI host");
            return;
        }
        if (!ti_dmsc_fwl_owner_ok(s, idx, hdr->host)) {
            ti_dmsc_answer(client, hdr, "host is not the firewall's owner");
            return;
        }
        s->fwl_owner[idx] = req->owner_index;
    }
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

/*
 * CONFIGURE_ISC_IDS (TISCI 12.02 security/isc_ids, 0x9019; PDK
 * tisci_sec_isc_ids.h: header, u32 subsystem_id): "programs the ISC
 * PrivIDs for all internal initiators within the specified subsystem",
 * "only supported on J784S4". subsystem_id 0 VPAC0, 1 VPAC1, 2 DMPAC:
 * ACK; "Passing an unsupported value ... returns an error": NAK, and
 * NAK on any other SoC. The model keeps no ISC state: no ISC of the
 * subsystems is modelled and no access is checked against a PrivID.
 *
 * HW-VERIFY(vpac): CONFIGURE_ISC_IDS ACKs whether or not the subsystem is powered; TI: TISCI says the subsystem "must be fully powered on ... undefined system behavior" otherwise, silent on the reply then; check: on an EVM send it for subsystem 0 with VPAC0 (TISCI device 399) off and read the reply's flags.
 */
static void ti_dmsc_handle_configure_isc_ids(TIDmscClient *client,
                                             TISciMsgHdr *hdr,
                                             uint16_t thread_id,
                                             const uint32_t *words,
                                             size_t nwords)
{
    TIDmscState *s = client->dmsc;
    uint32_t subsys = nwords > 2 ? words[2] : UINT32_MAX;

    if (g_strcmp0(s->soc, "j784s4")) {
        ti_dmsc_answer(client, hdr, "ISC IDs: J784S4 only");
        return;
    }
    ti_dmsc_answer(client, hdr, subsys <= 2 ? NULL :
                   "ISC IDs: subsystem_id not VPAC0, VPAC1 or DMPAC");
}

/*
 * INIT_FWL_DEVGRP (TISCI firewall_api, 0x9046): "initialize/reinitialize
 * the firewalls for a specific dev group ... Currently this service only
 * supports initializing the main domain firewalls (SOC_DEVGRP_MAIN)". The
 * MAIN devgrp's firewalls (the appendix IPs outside MCU/WKUP) go back to
 * their resets and system firmware's boot configuration. dgrp is the
 * devgrp flag (TISCI J784S4 devgrps: MAIN 0x1U << 1U); NAK for one without
 * MAIN or with other bits.
 */
#define TI_DMSC_DEVGRP_MAIN 0x2U

static void ti_dmsc_handle_init_fwl_devgrp(TIDmscClient *client,
                                           TISciMsgHdr *hdr,
                                           uint16_t thread_id,
                                           const uint32_t *words,
                                           size_t nwords)
{
    TIDmscState *s = client->dmsc;
    uint32_t dgrp = nwords > 2 ? words[2] : 0;

    if (dgrp != TI_DMSC_DEVGRP_MAIN) {
        ti_dmsc_answer(client, hdr, "only SOC_DEVGRP_MAIN is supported");
        return;
    }
    for (uint32_t f = 0; f < s->soc_data->num_fwls; f++) {
        if (s->soc_data->fwls[f].main) {
            ti_dmsc_fwl_reset_one(s, f);
        }
    }
    ti_dmsc_fwl_apply_boot(s, true, false);
    ti_dmsc_fwl_notify(s, -1);
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * ALLOW_FWL_CTRL_READ / FORBID_FWL_CTRL_READ (TISCI "Firewall and ISC
 * Safety Read Access Control", 0x902C/0x902D, HS-FS only: "Available in
 * GP: NO*", NAK there): "allow / disable the read access of the firewall
 * configuration region to the safety core". The model's reading: the
 * firewall (0x45000000-0x45624FFF) and ISC (0x45800000-0x458FFFFF)
 * regions of firewall 639 (boot regions 3-6, TIFS only) get pulsar_0
 * (Priv-ID 96, secure and non-secure, privileged) read in PERMISSION_1;
 * FORBID puts system firmware's boot value back.
 */
#define TI_DMSC_FWLMGR_ID 639
#define TI_DMSC_FWLMGR_SAFETY_READ ((96U << 16) | 0x0202U)

static void ti_dmsc_handle_fwl_ctrl_read(TIDmscClient *client,
                                         TISciMsgHdr *hdr,
                                         uint16_t thread_id,
                                         const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    bool allow = hdr->type == TISCI_MSG_ALLOW_FWL_CTRL_READ;
    int f = ti_dmsc_fwl_index(s, TI_DMSC_FWLMGR_ID);

    if (s->device_type == TI_DMSC_DEV_TYPE_GP) {
        ti_dmsc_answer(client, hdr, "not available on a GP device");
        return;
    }
    if (f < 0) {
        ti_dmsc_answer(client, hdr, "no firewall manager firewall");
        return;
    }
    for (uint32_t r = 3; r <= 6 && r < s->soc_data->fwls[f].regions; r++) {
        uint32_t *w = &s->fwl_regs[(s->fwl_first[f] + r) * TI_DMSC_FWL_WORDS];

        /* boot: PERMISSION_1 = PERMISSION_0 = tifs,rwd (TI's table) */
        w[2] = allow ? TI_DMSC_FWLMGR_SAFETY_READ : w[1];
    }
    s->fwl_ctrl_read = allow;
    ti_dmsc_fwl_notify(s, f);
    ti_dmsc_answer(client, hdr, NULL);
}

/* The _GLB loggers' exception lines to WKUP_DMSC0 (TRM 3.2.4.2.1). */
static void ti_dmsc_fwl_exception(void *opaque, int n, int level)
{
    TIDmscState *s = opaque;

    if (level) {
        s->fwl_exceptions++;
        trace_dmsc_fwl_exception(n, s->fwl_exceptions);
    }
}

/*
 * LPM_SAVE_ADDR tells the firmware where to save its context on suspend and
 * where to read it back on resume. TI's R5 SPL sends it on the J721E and
 * J784S4 before it loads the DM firmware, and again on a resume (TI U-Boot
 * 11.02.18 arch/arm/mach-k3/r5/common.c). Stored and ACKed; LPM_ENCRYPT
 * and LPM_DECRYPT keep their image there ("The J7 family's low-power").
 */
static void ti_dmsc_handle_lpm_save_addr(TIDmscClient *client,
                                         TISciMsgHdr *hdr, uint16_t thread_id,
                                         const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqLpmSaveAddr req = {0};
    TISciMsgHdr resp;

    if (nwords * sizeof(uint32_t) < sizeof(req)) {
        ti_dmsc_nak(client, hdr, "short LPM_SAVE_ADDR");
        return;
    }
    memcpy(&req, words, sizeof(req));
    s->lpm_ctx_addr = le64_to_cpu(req.ctx_addr);
    s->lpm_ctx_size = le32_to_cpu(req.size);

    trace_dmsc_handle_lpm_save_addr(ti_dmsc_host_name(s, hdr->host),
                                    s->lpm_ctx_addr, s->lpm_ctx_size);

    resp = ti_dmsc_set_resp_flags(hdr, 0);
    if (!ti_dmsc_client_respond(client, &resp, sizeof(resp))) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: Failed to push LPM_SAVE_ADDR response into "
                      "sec-proxy thread=%u\n",
                      client->tx_thread_id);
    }
}

/*
 * The J7 family's low-power modes (TISCI 11.02.15 pm/lpm.html, "Supported
 * low power modes" and "Device configuration and control APIs"; TISCI
 * general/core.html QUERY_FW_CAPS). The J784S4 has IO_ONLY_PLUS_DDR and
 * SOC_OFF, and of the LPM messages PREPARE_SLEEP, ENTER_SLEEP,
 * MIN_CONTEXT_RESTORE, LPM_ENCRYPT, LPM_DECRYPT, GET_SUSPEND_INITIATOR and
 * LPM_SAVE_ADDR; LPM_WAKE_REASON, SET_IO_ISOLATION, the constraints,
 * LPM_GET_NEXT_HOST_STATE and LPM_ABORT are AM62x-family only and stay
 * without a handler (NAK, as TI's Linux prints "Failed to get wake
 * reason" on a J7 resume).
 *
 * FW_CAPS (property "lpm", default on): GENERIC, IO_ONLY_PLUS_DDR (bit 6,
 * the one J7 mode with a bit), DM split, LPM image encryption (bit 11: TI
 * U-Boot 11.02.18 r5/common.c resume_to_dm_f() decrypts TF-A on every J7
 * resume), boardcfg managed (bit 12: the mode comes from the PM board
 * config, TI U-Boot board/ti/j784s4/pm-cfg.yaml lpm_cfg; TI's Linux then
 * sends nothing on suspend and re-sends its IRQs and clocks on resume,
 * ti_sci.c ti_sci_prepare_system_suspend, ti_sci_resume_noirq, sci-clk.c
 * ti_sci_clk_resume_noirq; TF-A v2.16 k3_psci.c offers SYSTEM_SUSPEND on
 * it), IRQ and clock context lost (bits 14, 15: what SOC_OFF loses). The
 * choice of bits is our reading of those sources: TI's J784S4 firmware
 * is a binary and its FW_CAPS word was not measured.
 *
 * Messages:
 * - PREPARE_SLEEP (any host): mode 2 or 5 is the next entry's mode, the
 *   context pointer is stored; another mode is a NAK (not on the J784S4).
 * - LPM_GET_NEXT_SYS_MODE: NAK (listed for the AM62x family only; TF-A
 *   v2.16 sends it when bit 12 is set and goes on after the NAK).
 * - ENTER_SLEEP (secure hosts only): a mode of 2 or 5 is taken, any other
 *   (TF-A e0c4d3903b sends DEEP_SLEEP) gives the selected one; proc_id and
 *   core_resume are kept for CORE_RESUME. Answered if asked (status 0),
 *   then the SoC enters the mode (ti_dmsc_set_lpm_enter(); none: NAK).
 * - MIN_CONTEXT_RESTORE (secure): ACK during a low-power exit, else a NAK
 *   ("registered only if ... low power mode exit is detected from MMR
 *   read").
 * - LPM_ENCRYPT: copies unencrypted_len bytes at unencrypted_addr into the
 *   LPM_SAVE_ADDR region behind a 16-byte header (magic "QLPM", length,
 *   CRC-32C): the model has no LPM key, so the blob is not encrypted, but
 *   it is checked. NAK without a region or if it does not fit.
 * - LPM_DECRYPT: copies a blob whose header and CRC check out to
 *   unencrypted_addr; else NAK.
 * - CORE_RESUME (TI U-Boot 11.02.18 ti_sci.h 0x0304, "TIFS will launch the
 *   TFA from the entrypoint saved via the ENTER_SLEEP message"): during a
 *   low-power exit the ENTER_SLEEP processor starts at core_resume in
 *   AArch64 EL3, and the exit is over; else NAK.
 * - GET_SUSPEND_INITIATOR: the board config's suspend_initiator (TI's
 *   pm-cfg.yaml: 0xa, A72_0).
 * - BOARD_CONFIG_PM: its lpm_cfg (magic 0x4c41: suspend_initiator,
 *   lpm_mode, TI U-Boot arch/arm/mach-k3/schema.yaml) is taken.
 * At the exit (ti_dmsc_lpm_exit()) every RM_IRQ_SET still in place is
 * released as RM_IRQ_RELEASE would (routes, INTA maps and event registers
 * cleared) and the clocks go back to their reset rates and parents.
 */
#define TI_DMSC_LPM_BLOB_MAGIC  0x4d504c51u     /* "QLPM" */
#define TI_DMSC_LPM_BLOB_HDR    16
#define TI_DMSC_BCFG_LPM_MAGIC  0x4c41

static void ti_dmsc_log_lpm(TIDmscState *s, uint16_t type, const char *what)
{
    if (!test_and_set_bit(type, s->unimp_logged)) {
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: message type 0x%04x (%s): %s\n",
                      type, ti_dmsc_message_name_from_id(type), what);
    }
}

static void ti_dmsc_lpm_ack(TIDmscClient *client, TISciMsgHdr *hdr,
                            const void *resp, size_t len)
{
    if (!ti_dmsc_client_respond(client, resp, len)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: Failed to push %s response "
                      "into sec-proxy thread=%u\n",
                      ti_dmsc_message_name_from_id(hdr->type),
                      client->tx_thread_id);
    }
}

static void ti_dmsc_lpm_ack_hdr(TIDmscClient *client, TISciMsgHdr *hdr)
{
    TISciMsgHdr resp = ti_dmsc_set_resp_flags(hdr, 0);

    ti_dmsc_lpm_ack(client, hdr, &resp, sizeof(resp));
}

static bool ti_dmsc_lpm_mode_ok(uint8_t mode)
{
    /* the J784S4 row of "Supported low power modes": 2 and 5 only */
    return mode == TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR ||
           mode == TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF;
}

uint8_t ti_dmsc_lpm_select(TIDmscState *s)
{
    if (ti_dmsc_lpm_mode_ok(s->lpm_next)) {
        return s->lpm_next;
    }
    return ti_dmsc_lpm_mode_ok(s->lpm_mode) ? s->lpm_mode :
           TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF;
}

void ti_dmsc_set_lpm_enter(TIDmscState *s,
                           void (*fn)(void *opaque, uint8_t mode),
                           void *opaque)
{
    s->lpm_enter = fn;
    s->lpm_enter_opaque = opaque;
}

void ti_dmsc_lpm_entered(TIDmscState *s, uint8_t mode)
{
    s->lpm_entered = mode;
    s->lpm_next = TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED;
    trace_dmsc_lpm(mode, "entered");
}

/* An ACKed RM_IRQ_SET is kept, an ACKed RM_IRQ_RELEASE drops its SET. */
static void ti_dmsc_lpm_irq_note(TIDmscState *s, const TISciMsgHdr *hdr,
                                 const uint32_t *words, size_t nwords)
{
    uint32_t w[TI_DMSC_LPM_IRQ_WORDS] = {0};
    size_t n = MIN(nwords, (size_t)TI_DMSC_LPM_IRQ_WORDS);

    if (!s->lpm) {
        return;
    }
    memcpy(w, words, n * sizeof(uint32_t));
    /* the same request: everything after the type, seq and flags */
    w[0] &= 0x00ff0000u;    /* the host */
    w[1] = 0;
    for (uint32_t i = 0; i < s->lpm_irq_count; i++) {
        if (!memcmp(s->lpm_irq_words[i], w, sizeof(w))) {
            if (hdr->type == TISCI_MSG_RM_IRQ_RELEASE) {
                s->lpm_irq_count--;
                memmove(s->lpm_irq_words[i], s->lpm_irq_words[i + 1],
                        (s->lpm_irq_count - i) * sizeof(w));
            }
            return;
        }
    }
    if (hdr->type != TISCI_MSG_RM_IRQ_SET) {
        return;
    }
    if (s->lpm_irq_count == TI_DMSC_LPM_IRQ_MAX) {
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: more than %u IRQ routes: the "
                      "newest is not dropped at a low-power exit\n",
                      TI_DMSC_LPM_IRQ_MAX);
        return;
    }
    memcpy(s->lpm_irq_words[s->lpm_irq_count++], w, sizeof(w));
}

/* SOC_OFF and IO_ONLY_PLUS_DDR lose the IRQ routes: release each one. */
static void ti_dmsc_lpm_irq_drop(TIDmscState *s)
{
    TIDmscClient quiet = {
        .dmsc = s,
        .sp = s->sec_proxy,
        .cur_req_wants_resp = false,    /* no answer goes out */
    };
    uint32_t n = s->lpm_irq_count;

    for (uint32_t i = n; i-- > 0;) {
        uint32_t w[TI_DMSC_LPM_IRQ_WORDS];
        TISciMsgHdr hdr;

        memcpy(w, s->lpm_irq_words[i], sizeof(w));
        w[0] = (w[0] & 0x00ff0000u) | TISCI_MSG_RM_IRQ_RELEASE;
        memcpy(&hdr, w, sizeof(hdr));
        s->lpm_last_nak = false;
        ti_dmsc_handle_rm_irq(&quiet, &hdr, 0, w, TI_DMSC_LPM_IRQ_WORDS);
        if (s->lpm_last_nak) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: low-power exit: an IRQ "
                          "route (src %u index %u) could not be released\n",
                          (w[3] & 0xffff), w[3] >> 16);
        }
    }
    s->lpm_irq_count = 0;
    trace_dmsc_lpm(n, "IRQ routes dropped");
}

/* ... and the clock settings: back to the reset rates and parents. */
static void ti_dmsc_lpm_clk_drop(TIDmscState *s)
{
    const TIDmscSocData *soc = s->soc_data;

    for (size_t i = 0; i < soc->num_clocks; i++) {
        s->clk_rate[i] = soc->clocks[i].rate_hz;
        s->clk_parent[i] = soc->clocks[i].default_parent;
        s->clk_state[i] = TISCI_MSG_VALUE_CLOCK_SW_STATE_AUTO;
        s->clk_allow[i] = 0;
    }
    if (s->clk_map) {
        ti_dmsc_clk_engine_eval(s);
        if (s->spl_clocks && ti_dmsc_clk_engine_on(s)) {
            ti_dmsc_clk_engine_spl(s);
        }
        ti_dmsc_clk_outs_update(s, true);
    }
}

void ti_dmsc_lpm_exit(TIDmscState *s, bool cold)
{
    /* under the BQL, as the bottom half runs the handlers */
    ti_dmsc_lpm_irq_drop(s);
    ti_dmsc_lpm_clk_drop(s);
    s->lpm_next = TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED;
    /* cold: TI's R5 SPL restores the rest (MIN_CONTEXT_RESTORE ...) */
    s->lpm_resuming = cold;
    trace_dmsc_lpm(s->lpm_entered, cold ? "exit, boot path to resume" :
                   "exit, resumed");
}

static void ti_dmsc_handle_prepare_sleep(TIDmscClient *client,
                                         TISciMsgHdr *hdr, uint16_t thread_id,
                                         const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqPrepareSleep req = {0};

    if (nwords * sizeof(uint32_t) < offsetof(struct TisciMsgReqPrepareSleep,
                                             ctx_lo) + 1) {
        ti_dmsc_nak(client, hdr, "short PREPARE_SLEEP");
        return;
    }
    memcpy(&req, words, MIN(nwords * sizeof(uint32_t), sizeof(req)));
    if (!ti_dmsc_lpm_mode_ok(req.mode)) {
        ti_dmsc_nak(client, hdr, "PREPARE_SLEEP mode not on this SoC");
        return;
    }
    s->lpm_next = req.mode;
    trace_dmsc_lpm(req.mode, "prepared");
    ti_dmsc_lpm_ack_hdr(client, hdr);
}

/*
 * LPM_GET_NEXT_SYS_MODE: TISCI 12.02.03 pm/lpm.html lists it for "am62x,
 * am62ax, am62px" only, so the J784S4 NAKs it. TF-A v2.16 sends it on any
 * K3 SoC whose FW_CAPS has the boardcfg managed bit (plat/ti/k3/common/
 * k3_psci.c l.289, k3_pwr_domain_suspend_dm_managed()), logs "Failed to
 * fetch next system mode" on the NAK and goes on with ENTER_SLEEP
 * DEEP_SLEEP, for which this model enters the selected mode (below).
 * HW-VERIFY(tisci): LPM_GET_NEXT_SYS_MODE (0x030d) is NAKed on the J784S4; TI: pm/lpm "Supported For: am62x, am62ax, am62px", while TI's TF-A v2.16 k3_psci.c l.289 sends it on boardcfg-managed SoCs; check: send 0x030d from host 12 on a board, see ACK or NAK (or TF-A's "Failed to fetch next system mode" at suspend)
 */
static void ti_dmsc_handle_get_next_sys_mode(TIDmscClient *client,
                                             TISciMsgHdr *hdr,
                                             uint16_t thread_id,
                                             const uint32_t *words,
                                             size_t nwords)
{
    ti_dmsc_nak(client, hdr, "LPM_GET_NEXT_SYS_MODE is not on this SoC");
}

/* HW-VERIFY(tisci): ENTER_SLEEP (0x0301) with a mode other than IO_ONLY_PLUS_DDR (2) or SOC_OFF (5) is not NAKed: the mode PREPARE_SLEEP or the PM board configuration's lpm_cfg selected is entered instead (TI's TF-A sends DEEP_SLEEP); TI: pm/lpm lists IO_ONLY_PLUS_DDR and SOC_OFF as the J784S4's modes; what ENTER_SLEEP does with another mode on a boardcfg-managed SoC is not said (reading from TF-A's use); check: suspend an EVM from Linux (echo mem > /sys/power/state) with TI's SDK firmware and pm-cfg: the board entering the lpm_cfg mode although TF-A's ENTER_SLEEP names DEEP_SLEEP confirms it; a TF-A/Linux suspend failure contradicts it */
static void ti_dmsc_handle_enter_sleep(TIDmscClient *client,
                                       TISciMsgHdr *hdr, uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqEnterSleep req = {0};
    struct TisciMsgRespEnterSleep resp = {0};
    uint8_t mode;

    if (!client->secure) {
        ti_dmsc_nak(client, hdr, "ENTER_SLEEP is secure queue only");
        return;
    }
    if (nwords * sizeof(uint32_t) < sizeof(req)) {
        ti_dmsc_nak(client, hdr, "short ENTER_SLEEP");
        return;
    }
    if (!s->lpm_enter) {
        ti_dmsc_nak(client, hdr, "no low-power entry on this SoC");
        return;
    }
    memcpy(&req, words, sizeof(req));
    mode = ti_dmsc_lpm_mode_ok(req.mode) ? req.mode : ti_dmsc_lpm_select(s);
    s->lpm_proc_id = req.proc_id;
    s->lpm_core_resume = (uint64_t)le32_to_cpu(req.core_resume_hi) << 32 |
                         le32_to_cpu(req.core_resume_lo);
    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    ti_dmsc_lpm_ack(client, hdr, &resp, sizeof(resp));
    s->lpm_enter(s->lpm_enter_opaque, mode);
}

static void ti_dmsc_handle_min_context_restore(TIDmscClient *client,
                                               TISciMsgHdr *hdr,
                                               uint16_t thread_id,
                                               const uint32_t *words,
                                               size_t nwords)
{
    if (!client->secure) {
        ti_dmsc_nak(client, hdr, "MIN_CONTEXT_RESTORE is secure queue only");
    } else if (!client->dmsc->lpm_resuming) {
        ti_dmsc_nak(client, hdr, "cold boot, no low-power exit to restore "
                    "from");
    } else {
        trace_dmsc_lpm(client->dmsc->lpm_entered, "context restored");
        ti_dmsc_lpm_ack_hdr(client, hdr);
    }
}

static MemTxResult ti_dmsc_lpm_copy(hwaddr dst, hwaddr src, uint32_t len,
                                    uint32_t *crc)
{
    MemTxAttrs attrs = { .secure = 1 };
    g_autofree uint8_t *buf = g_malloc(len);
    MemTxResult r;

    r = address_space_read(&address_space_memory, src, attrs, buf, len);
    if (r == MEMTX_OK && crc) {
        *crc = crc32c(0xffffffff, buf, len);
    }
    if (r == MEMTX_OK) {
        r = address_space_write(&address_space_memory, dst, attrs, buf, len);
    }
    return r;
}

static void ti_dmsc_handle_lpm_encrypt(TIDmscClient *client,
                                       TISciMsgHdr *hdr, uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    MemTxAttrs attrs = { .secure = 1 };
    struct TisciMsgReqLpmEncrypt req = {0};
    uint32_t len, crc = 0, h[4];

    if (nwords * sizeof(uint32_t) < sizeof(req)) {
        ti_dmsc_nak(client, hdr, "short LPM_ENCRYPT");
        return;
    }
    memcpy(&req, words, sizeof(req));
    len = le32_to_cpu(req.unencrypted_len);
    if (!s->lpm_ctx_addr || !len ||
        len > s->lpm_ctx_size - MIN(s->lpm_ctx_size, TI_DMSC_LPM_BLOB_HDR)) {
        ti_dmsc_nak(client, hdr, "no LPM_SAVE_ADDR region for the image");
        return;
    }
    if (ti_dmsc_lpm_copy(s->lpm_ctx_addr + TI_DMSC_LPM_BLOB_HDR,
                         le64_to_cpu(req.unencrypted_addr), len,
                         &crc) != MEMTX_OK) {
        ti_dmsc_nak(client, hdr, "LPM_ENCRYPT: bus error");
        return;
    }
    h[0] = cpu_to_le32(TI_DMSC_LPM_BLOB_MAGIC);
    h[1] = cpu_to_le32(len);
    h[2] = cpu_to_le32(crc);
    h[3] = 0;
    address_space_write(&address_space_memory, s->lpm_ctx_addr, attrs, h,
                        sizeof(h));
    s->lpm_blob_len = len;
    ti_dmsc_log_lpm(s, hdr->type, "the image is kept unencrypted (no LPM "
                    "key), with a CRC-32C check");
    trace_dmsc_lpm(len, "image saved");
    ti_dmsc_lpm_ack_hdr(client, hdr);
}

static void ti_dmsc_handle_lpm_decrypt(TIDmscClient *client,
                                       TISciMsgHdr *hdr, uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    MemTxAttrs attrs = { .secure = 1 };
    struct TisciMsgReqLpmEncrypt req = {0};
    uint32_t h[4] = {0}, len;
    g_autofree uint8_t *buf = NULL;

    if (nwords * sizeof(uint32_t) < offsetof(struct TisciMsgReqLpmEncrypt,
                                             unencrypted_len)) {
        ti_dmsc_nak(client, hdr, "short LPM_DECRYPT");
        return;
    }
    memcpy(&req, words, MIN(nwords * sizeof(uint32_t), sizeof(req)));
    if (!s->lpm_ctx_addr ||
        address_space_read(&address_space_memory, s->lpm_ctx_addr, attrs, h,
                           sizeof(h)) != MEMTX_OK ||
        le32_to_cpu(h[0]) != TI_DMSC_LPM_BLOB_MAGIC) {
        ti_dmsc_nak(client, hdr, "no LPM image to decrypt");
        return;
    }
    len = le32_to_cpu(h[1]);
    if (!len || len > s->lpm_ctx_size - MIN(s->lpm_ctx_size,
                                            TI_DMSC_LPM_BLOB_HDR)) {
        ti_dmsc_nak(client, hdr, "LPM image length out of its region");
        return;
    }
    buf = g_malloc(len);
    if (address_space_read(&address_space_memory,
                           s->lpm_ctx_addr + TI_DMSC_LPM_BLOB_HDR, attrs, buf,
                           len) != MEMTX_OK ||
        crc32c(0xffffffff, buf, len) != le32_to_cpu(h[2])) {
        ti_dmsc_nak(client, hdr, "LPM image fails its check");
        return;
    }
    if (address_space_write(&address_space_memory,
                            le64_to_cpu(req.unencrypted_addr), attrs, buf,
                            len) != MEMTX_OK) {
        ti_dmsc_nak(client, hdr, "LPM_DECRYPT: bus error");
        return;
    }
    trace_dmsc_lpm(len, "image restored");
    ti_dmsc_lpm_ack_hdr(client, hdr);
}

void ti_dmsc_lpm_core_resume(TIDmscState *s)
{
    int core = ti_dmsc_core_by_proc(s, s->lpm_proc_id);

    if (core < 0 || !s->lpm_core_resume) {
        return;
    }
    s->lpm_resuming = false;
    ti_dmsc_core_resume(s, core, s->lpm_core_resume);
    trace_dmsc_lpm(s->lpm_entered, "core resumed");
}

static void ti_dmsc_handle_core_resume(TIDmscClient *client,
                                       TISciMsgHdr *hdr, uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    int core = ti_dmsc_core_by_proc(s, s->lpm_proc_id);

    if (!s->lpm_resuming) {
        ti_dmsc_nak(client, hdr, "no low-power exit to resume from");
        return;
    }
    if (core < 0) {
        ti_dmsc_nak(client, hdr, "ENTER_SLEEP's processor is not an A72");
        return;
    }
    ti_dmsc_lpm_ack_hdr(client, hdr);
    s->lpm_resuming = false;
    ti_dmsc_core_resume(s, core, s->lpm_core_resume);
    trace_dmsc_lpm(s->lpm_entered, "core resumed");
}

static void ti_dmsc_handle_get_suspend_initiator(TIDmscClient *client,
                                                 TISciMsgHdr *hdr,
                                                 uint16_t thread_id,
                                                 const uint32_t *words,
                                                 size_t nwords)
{
    struct TisciMsgRespGetSuspendInitiator resp = {0};

    resp.hdr = ti_dmsc_set_resp_flags(hdr, 0);
    resp.current_initiator = cpu_to_le32(client->dmsc->lpm_initiator);
    ti_dmsc_lpm_ack(client, hdr, &resp, sizeof(resp));
}

/* BOARD_CONFIG_PM's lpm_cfg sub-block (TI U-Boot schema.yaml pm-cfg) */
static void ti_dmsc_board_config_pm(TIDmscClient *client,
                                    const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    AddressSpace *as = (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu)
                       ? &s->auth_as_mcu : &address_space_memory;
    MemTxAttrs attrs = { .secure = 1 };
    uint64_t addr;
    uint16_t size, off = 2;     /* after rev: boardcfg_abi_maj, _min */
    uint8_t b[8];

    if (!s->lpm || nwords < 5) {
        return;
    }
    addr = ((uint64_t)words[3] << 32) | words[2];
    size = words[4] & 0xffff;
    while (off + sizeof(b) <= size) {
        uint16_t sz;

        if (address_space_read(as, addr + off, attrs, b, sizeof(b)) !=
            MEMTX_OK) {
            return;
        }
        sz = lduw_le_p(b + 2);
        if (lduw_le_p(b) == TI_DMSC_BCFG_LPM_MAGIC) {
            s->lpm_initiator = b[4];
            if (ti_dmsc_lpm_mode_ok(b[5])) {
                s->lpm_mode = b[5];
            } else {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: PM board config "
                              "lpm_mode 0x%x is not a mode of this SoC\n",
                              b[5]);
            }
            return;
        }
        if (sz < 4) {
            return;
        }
        off += sz;
    }
}

static int ti_dmsc_rm_row_cmp(const void *a, const void *b)
{
    const TIDmscRmRange *x = a, *y = b;

    if (x->type != y->type) {
        return x->type < y->type ? -1 : 1;
    }
    if (x->host != y->host) {
        return x->host < y->host ? -1 : 1;
    }
    return x->start < y->start ? -1 : x->start > y->start;
}

/* Remove rows of (type, host) from @rows; any type if @any_type. */
static void ti_dmsc_rm_rows_remove(GArray *rows, uint16_t type, uint8_t host,
                                   bool any_type)
{
    for (guint i = rows->len; i-- > 0;) {
        TIDmscRmRange *r = &g_array_index(rows, TIDmscRmRange, i);

        if (r->host == host && (any_type || r->type == type)) {
            g_array_remove_index(rows, i);
        }
    }
}

/*
 * The RM table with "rm-host-alias" and "rm-ranges" applied; the SoC's
 * own table if neither is set (the default: host 12 is the only A72 host
 * with rows, TI's rm-cfg.yaml's Linux host).
 */
static bool ti_dmsc_build_rm(TIDmscState *s, Error **errp)
{
    const TIDmscRmTable *base = s->soc_data->rm;
    g_auto(GStrv) aliases = ti_dmsc_split_list(s->rm_alias_spec);
    g_auto(GStrv) rows_spec = ti_dmsc_split_list(s->rm_ranges_spec);
    g_autoptr(GArray) rows = NULL;

    s->rm = base;
    if (!aliases[0] && !rows_spec[0]) {
        return true;
    }
    if (!base) {
        error_setg(errp, "ti-dmsc: rm-ranges and rm-host-alias need a SoC "
                   "with an RM table (j784s4)");
        return false;
    }
    rows = g_array_sized_new(false, false, sizeof(TIDmscRmRange),
                             base->num_ranges);
    g_array_append_vals(rows, base->ranges, base->num_ranges);

    for (gchar **a = aliases; *a; a++) {
        unsigned dst, src;
        char end;

        if (sscanf(*a, "%u=%u%c", &dst, &src, &end) != 2 || dst > 255 ||
            src > 255) {
            error_setg(errp, "ti-dmsc: rm-host-alias '%s' is not DST=SRC",
                       *a);
            return false;
        }
        ti_dmsc_rm_rows_remove(rows, 0, dst, true);
        for (size_t i = 0; i < base->num_ranges; i++) {
            if (base->ranges[i].host == src) {
                TIDmscRmRange r = base->ranges[i];

                r.host = dst;
                g_array_append_val(rows, r);
            }
        }
    }

    /* Rows of one (type, host) in rm-ranges replace the table's. */
    for (gchar **e = rows_spec; *e; e++) {
        unsigned host, devid, sub, start, num;
        char end;
        uint16_t type;

        if (sscanf(*e, "%u:%u:%u:%u:%u%c", &host, &devid, &sub, &start, &num,
                   &end) != 5 || host > 255 || devid > 0x3ff || sub > 0x3f ||
            start > 0xffff || num > 0xffff || start + num > 0x10000) {
            error_setg(errp, "ti-dmsc: rm-ranges '%s' is not "
                       "HOST:DEV:SUBTYPE:START:NUM", *e);
            return false;
        }
        type = (devid << 6) | sub;
        for (gchar **p = rows_spec; p < e; p++) {
            unsigned h2, d2, s2;

            if (sscanf(*p, "%u:%u:%u:", &h2, &d2, &s2) == 3 && h2 == host &&
                d2 == devid && s2 == sub) {
                goto add;   /* the group was replaced by an earlier entry */
            }
        }
        ti_dmsc_rm_rows_remove(rows, type, host, false);
    add:
        if (num) {
            TIDmscRmRange r = { .type = type, .host = host,
                                .start = start, .num = num };

            g_array_append_val(rows, r);
        }
    }

    g_array_sort(rows, ti_dmsc_rm_row_cmp);
    for (guint i = 2; i < rows->len; i++) {
        TIDmscRmRange *r = &g_array_index(rows, TIDmscRmRange, i);
        TIDmscRmRange *q = &g_array_index(rows, TIDmscRmRange, i - 2);

        if (q->type == r->type && q->host == r->host) {
            error_setg(errp, "ti-dmsc: host %u has more than two RM rows of "
                       "device %u subtype %u", r->host, r->type >> 6,
                       r->type & 0x3f);
            return false;
        }
    }
    s->rm_merged.num_ranges = rows->len;
    s->rm_merged.ranges = (const TIDmscRmRange *)
                          g_array_free(g_steal_pointer(&rows), false);
    s->rm_merged.nak_devs = base->nak_devs;
    s->rm_merged.num_nak_devs = base->num_nak_devs;
    s->rm_merged.nak_hosts = base->nak_hosts;
    s->rm_merged.num_nak_hosts = base->num_nak_hosts;
    s->rm = &s->rm_merged;
    return true;
}

static void ti_dmsc_realize(DeviceState *dev, Error **errp)
{
    ERRP_GUARD();
    TIDmscState *s = TI_DMSC(dev);

    if (!s->sec_proxy) {
        error_setg(errp, "ti-dmsc: 'sec-proxy' link not set");
        return;
    }

    s->soc_data = ti_dmsc_soc_find(s->soc);
    if (!s->soc_data) {
        error_setg(errp, "ti-dmsc: unknown soc '%s' (am64x or j784s4)",
                   s->soc);
        return;
    }
    if (s->fw_description &&
        strlen(s->fw_description) >= TI_DMSC_FW_DESC_SIZE) {
        error_setg(errp, "ti-dmsc: fw-description has more than %d "
                   "characters", TI_DMSC_FW_DESC_SIZE - 1);
        return;
    }
    if (!ti_dmsc_build_rm(s, errp)) {
        return;
    }
    s->dev_hw_state = g_new0(uint8_t, s->soc_data->dev_id_limit);
    ti_dmsc_fwl_alloc(s);
    s->dev_prog_state = g_new0(uint8_t, s->soc_data->dev_id_limit);
    s->dev_resets = g_new0(uint32_t, s->soc_data->dev_id_limit);
    s->vm_num_dev_hosts = s->soc_data->dev_id_limit *
                          (s->soc_data->num_hosts + 1);
    s->dev_host_state = g_new0(uint8_t, s->vm_num_dev_hosts);
    s->dev_excl = g_new0(uint8_t, s->soc_data->dev_id_limit);
    s->dev_flags = g_new0(uint16_t, s->soc_data->dev_id_limit);
    s->dev_ctx_loss = g_new0(uint32_t, s->soc_data->dev_id_limit);
    s->dev_was_on = g_new0(uint8_t, s->soc_data->dev_id_limit);
    s->clk_rate = g_new0(uint64_t, s->soc_data->num_clocks);
    s->clk_parent = g_new0(uint16_t, s->soc_data->num_clocks);
    s->clk_state = g_new0(uint8_t, s->soc_data->num_clocks);
    s->clk_allow = g_new0(uint8_t, s->soc_data->num_clocks);
    s->vm_num_devs = s->soc_data->dev_id_limit;
    s->vm_num_clocks = s->soc_data->num_clocks;
    if (s->soc_data == &ti_dmsc_soc_j784s4) {
        s->clk_map = &ti_dmsc_j784s4_clk;
    }
    if (s->clk_map) {
        const TIDmscClkMap *map = s->clk_map;

        s->vm_num_clk_outs = map->num_outs;
        s->clk_out = g_new0(Clock *, map->num_outs);
        s->clk_out_idx = g_new0(int, map->num_outs);
        s->clk_out_hz = g_new0(uint32_t, map->num_outs);
        s->clk_out_logged = g_new0(bool, map->num_outs);
        s->clksel_logged = g_new0(bool, map->num_sels);
        s->clk_link_idx = g_new0(int, map->num_links);
        for (size_t i = 0; i < map->num_links; i++) {
            s->clk_link_idx[i] = ti_dmsc_soc_clock_index(s->soc_data,
                                                         map->links[i].dev,
                                                         map->links[i].clk);
            /* a clock linked twice keeps its first (hand-written) link */
            for (size_t j = 0; j < i && s->clk_link_idx[i] >= 0; j++) {
                if (s->clk_link_idx[j] == s->clk_link_idx[i]) {
                    s->clk_link_idx[i] = -1;
                }
            }
        }
        for (size_t i = 0; i < map->num_outs; i++) {
            g_autofree char *name = g_strdup_printf("clk-out-%u-%u",
                                                    map->outs[i].dev,
                                                    map->outs[i].clk);

            s->clk_out_idx[i] = ti_dmsc_soc_clock_index(s->soc_data,
                                                        map->outs[i].dev,
                                                        map->outs[i].clk);
            if (s->clk_out_idx[i] < 0) {
                error_setg(errp, "ti-dmsc: clock output %s not in the "
                           "clock table", name);
                return;
            }
            s->clk_out[i] = qdev_init_clock_out(dev, name);
        }
        /* Catch a data mistake at start-up, not at a guest's write. */
        for (size_t n = 0; n < map->num_sels; n++) {
            const TIDmscClkSel *e = &map->sels[n];
            uint16_t pdev = e->rate_dev ? e->rate_dev : e->sel_dev;
            int sel = ti_dmsc_soc_clock_index(s->soc_data, e->sel_dev,
                                              e->sel_clk);
            bool ok = sel >= 0 &&
                (e->rate_dev || ti_dmsc_soc_clock_has_parent(s->soc_data, sel,
                                                             e->map[0]));

            for (unsigned v = 0; ok && v < e->num_vals; v++) {
                ok = ti_dmsc_soc_clock_index(s->soc_data, pdev,
                                             e->map[v]) >= 0;
            }
            if (ok && e->follow_dev) {
                int m = ti_dmsc_soc_clock_index(s->soc_data, e->follow_dev,
                                                e->follow_mux);
                ok = m >= 0 &&
                    ti_dmsc_soc_clock_has_parent(s->soc_data, m,
                                                 e->follow_clk);
            }
            if (!ok) {
                error_setg(errp, "ti-dmsc: clock select %zu (%u/%u) does "
                           "not match the clock table", n, e->sel_dev,
                           e->sel_clk);
                return;
            }
        }
    }

    s->msg_words = ti_sec_proxy_get_msg_words(s->sec_proxy);
    if (s->msg_words == 0) {
        /* Fallback if sec-proxy does not provide it yet. */
        s->msg_words = TI_DMSC_MAX_WORDS;
    }

    if (s->msg_words > TI_DMSC_MAX_WORDS) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-dmsc: msg_words=%u too large, clamping to %u\n",
                      s->msg_words, TI_DMSC_MAX_WORDS);
        s->msg_words = TI_DMSC_MAX_WORDS;
    }

    if (s->num_rx_threads || s->num_tx_threads) {
        if (s->num_rx_threads != s->num_tx_threads) {
            error_setg(
                errp,
                "ti-dmsc: rx-threads and tx-threads must have the same length");
            return;
        }
        if (s->num_rx_threads == 0) {
            error_setg(errp, "ti-dmsc: rx-threads list is empty");
            return;
        }
        s->num_clients = s->num_rx_threads;
        s->clients = g_new0(TIDmscClient, s->num_clients);
        for (uint32_t i = 0; i < s->num_clients; i++) {
            s->clients[i].dmsc = s;
            s->clients[i].rx_thread_id = s->rx_thread_ids[i];
            s->clients[i].tx_thread_id = s->tx_thread_ids[i];
        }
    } else {
        s->num_clients = 1;
        s->clients = g_new0(TIDmscClient, s->num_clients);
        s->clients[0].dmsc = s;
        s->clients[0].rx_thread_id = s->rx_thread_id;
        s->clients[0].tx_thread_id = s->tx_thread_id;
    }

    if (s->num_rx_thread_proxies &&
        s->num_rx_thread_proxies != s->num_clients) {
        error_setg(errp, "ti-dmsc: rx-thread-proxies needs one entry per "
                   "rx thread");
        return;
    }
    for (uint32_t i = 0; i < s->num_clients; i++) {
        uint8_t p = s->num_rx_thread_proxies ? s->rx_thread_proxies[i] : 0;

        if (p > 1 || (p == 1 && !s->sec_proxy_mcu)) {
            error_setg(errp, "ti-dmsc: rx thread %u: proxy %u not linked",
                       s->clients[i].rx_thread_id, p);
            return;
        }
        s->clients[i].sp = p ? s->sec_proxy_mcu : s->sec_proxy;
        if (s->clients[i].rx_thread_id >= s->clients[i].sp->num_threads ||
            s->clients[i].tx_thread_id >= s->clients[i].sp->num_threads) {
            error_setg(errp, "ti-dmsc: rx thread %u / tx thread %u past "
                       "the %s proxy's %u threads",
                       s->clients[i].rx_thread_id, s->clients[i].tx_thread_id,
                       p ? "mcu" : "main", s->clients[i].sp->num_threads);
            return;
        }
    }
    if (s->sec_proxy_boot &&
        s->boot_notify_thread >= s->sec_proxy_boot->num_threads) {
        error_setg(errp, "ti-dmsc: boot-notify-thread %u past the boot "
                   "proxy's threads", s->boot_notify_thread);
        return;
    }

    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (s->clients[i].sp != s->sec_proxy) {
            /* sec-proxy-mcu: only "mcu-secure-rx-threads" applies. */
            for (uint32_t j = 0; j < s->num_mcu_secure_rx_threads; j++) {
                if (s->clients[i].rx_thread_id ==
                    s->mcu_secure_rx_threads[j]) {
                    s->clients[i].secure = true;
                    break;
                }
            }
            continue;
        }
        for (uint32_t j = 0; j < s->num_secure_rx_threads; j++) {
            if (s->clients[i].rx_thread_id == s->secure_rx_threads[j]) {
                s->clients[i].secure = true;
                break;
            }
        }
        for (uint32_t j = 0; j < s->num_quiet_secure_rx_threads; j++) {
            if (s->clients[i].rx_thread_id == s->quiet_secure_rx_threads[j]) {
                s->clients[i].secure = true;
                s->clients[i].no_boot_notification = true;
                break;
            }
        }
    }

    if ((s->num_rx_thread_hosts &&
         s->num_rx_thread_hosts != s->num_clients) ||
        (s->num_rx_thread_flags &&
         s->num_rx_thread_flags != s->num_clients)) {
        error_setg(errp, "ti-dmsc: rx-thread-hosts and rx-thread-flags need "
                   "one entry per rx thread");
        return;
    }
    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (s->num_rx_thread_hosts) {
            s->clients[i].host = s->rx_thread_hosts[i];
        }
        if (s->num_rx_thread_flags) {
            s->clients[i].secure = s->rx_thread_flags[i] & TI_DMSC_RX_SECURE;
            s->clients[i].no_boot_notification =
                s->rx_thread_flags[i] & TI_DMSC_RX_QUIET;
            s->clients[i].forward = s->rx_thread_flags[i] & TI_DMSC_RX_FORWARD;
        }
    }

    if (s->num_rx_thread_depths &&
        s->num_rx_thread_depths != s->num_clients) {
        error_setg(errp, "ti-dmsc: rx-thread-depths needs one entry per "
                   "rx thread");
        return;
    }
    for (uint32_t i = 0; i < s->num_clients; i++) {
        uint32_t d = s->num_rx_thread_depths ? s->rx_thread_depths[i]
                                             : TI_DMSC_QUEUE_DEFAULT;

        if (d < 1 || d > TI_DMSC_QUEUE_MAX) {
            error_setg(errp, "ti-dmsc: rx thread %u: depth %u not in 1..%d",
                       s->clients[i].rx_thread_id, d, TI_DMSC_QUEUE_MAX);
            return;
        }
        s->clients[i].queue_depth = d;
    }

    ti_dmsc_cores_realize(s);
    ti_dmsc_r5_realize(s);
    s->msg_handler[TISCI_MSG_PROC_RELEASE] = ti_dmsc_stop_proc;
    s->msg_handler[TISCI_MSG_PROC_REQUEST] = ti_dmsc_start_proc;
    s->msg_handler[TISCI_MSG_PROC_HANDOVER] = ti_dmsc_handover_proc;
    s->msg_handler[TISCI_MSG_SET_CTRL] = ti_dmsc_handle_proc_set_ctrl;
    s->msg_handler[TISCI_MSG_SYS_RESET] = ti_dmsc_handle_sys_reset;
    s->msg_handler[TISCI_MSG_QUERY_FW_CAPS] = ti_dmsc_query_hw_caps;
    s->msg_handler[TISCI_MSG_GET_TRACE_CONFIG] = ti_dmsc_get_trace_config;
    if (s->soc_data->dm_version) {
        s->msg_handler[TISCI_MSG_DM_VERSION] = ti_dmsc_dm_version;
        /* the J7 family's LPM messages (DM split SoCs here: the J784S4) */
        s->msg_handler[TISCI_MSG_PREPARE_SLEEP] =
            ti_dmsc_handle_prepare_sleep;
        s->msg_handler[TISCI_MSG_ENTER_SLEEP] = ti_dmsc_handle_enter_sleep;
        s->msg_handler[TISCI_MSG_MIN_CONTEXT_RESTORE] =
            ti_dmsc_handle_min_context_restore;
        s->msg_handler[TISCI_MSG_LPM_ENCRYPT] = ti_dmsc_handle_lpm_encrypt;
        s->msg_handler[TISCI_MSG_LPM_DECRYPT] = ti_dmsc_handle_lpm_decrypt;
        s->msg_handler[TISCI_MSG_CORE_RESUME] = ti_dmsc_handle_core_resume;
        s->msg_handler[TISCI_MSG_LPM_GET_NEXT_SYS_MODE] =
            ti_dmsc_handle_get_next_sys_mode;
        s->msg_handler[TISCI_MSG_GET_SUSPEND_INITIATOR] =
            ti_dmsc_handle_get_suspend_initiator;
    }
    s->msg_handler[TISCI_MSG_VERSION] = ti_dmsc_get_version;
    if (s->soc_data->msmc_size) {
        s->msg_handler[TISCI_MSG_QUERY_MSMC] = ti_dmsc_handle_query_msmc;
    }
    s->msg_handler[TISCI_MSG_GET_DEVICE] = ti_dmsc_handle_get_device;
    s->msg_handler[TISCI_MSG_SET_DEVICE] = ti_dmsc_handle_set_device_state;
    s->msg_handler[TISCI_MSG_GET_STATUS] = ti_dmsc_handle_get_status;
    s->msg_handler[TISCI_MSG_WAIT_PROC_BOOT_STATUS] =
        ti_dmsc_handle_wait_proc_boot_status;
    s->msg_handler[TISCI_MSG_SET_DEVICE_RESETS] =
        ti_dmsc_handle_set_device_resets;
    s->msg_handler[TISCI_MSG_GET_CLOCK] = ti_dmsc_handle_get_clock;
    s->msg_handler[TISCI_MSG_SET_CLOCK] = ti_dmsc_handle_set_clock;
    s->msg_handler[TISCI_MSG_GET_CLOCK_PARENT] =
        ti_dmsc_handle_get_clock_parent;
    s->msg_handler[TISCI_MSG_GET_NUM_CLOCK_PARENTS] =
        ti_dmsc_handle_get_clock_parents;
    s->msg_handler[TISCI_MSG_SET_CLOCK_PARENT] =
        ti_dmsc_handle_set_clock_parent;
    s->msg_handler[TISCI_MSG_QUERY_FREQ] = ti_dmsc_handle_query_freq;
    s->msg_handler[TISCI_MSG_GET_FREQ] = ti_dmsc_handle_get_freq;
    s->msg_handler[TISCI_MSG_SET_FREQ] = ti_dmsc_handle_set_freq;
    s->msg_handler[TISCI_MSG_SET_CONFIG] = ti_dmsc_handle_proc_set_config;
    s->msg_handler[TISCI_MSG_BOARD_CONFIG] = ti_dmsc_handle_board_config;
    s->msg_handler[TISCI_MSG_BOARD_CONFIG_RM] = ti_dmsc_handle_board_config;
    s->msg_handler[TISCI_MSG_BOARD_CONFIG_PM] = ti_dmsc_handle_board_config;
    s->msg_handler[TISCI_MSG_FWL_SET] = ti_dmsc_handle_fwl_set;
    s->msg_handler[TISCI_MSG_FWL_GET] = ti_dmsc_handle_fwl_get;
    s->msg_handler[TISCI_MSG_FWL_CHANGE_OWNER] =
        ti_dmsc_handle_fwl_change_owner;
    s->msg_handler[TISCI_MSG_INIT_FWL_DEVGRP] = ti_dmsc_handle_init_fwl_devgrp;
    s->msg_handler[TISCI_MSG_CONFIGURE_ISC_IDS] =
        ti_dmsc_handle_configure_isc_ids;
    s->msg_handler[TISCI_MSG_ALLOW_FWL_CTRL_READ] =
        ti_dmsc_handle_fwl_ctrl_read;
    s->msg_handler[TISCI_MSG_FORBID_FWL_CTRL_READ] =
        ti_dmsc_handle_fwl_ctrl_read;
    s->msg_handler[TISCI_MSG_LPM_SAVE_ADDR] = ti_dmsc_handle_lpm_save_addr;
    s->msg_handler[TISCI_MSG_RM_GET_RESOURCE_RANGE] = ti_dmsc_handle_rm_range;
    s->msg_handler[TISCI_MSG_RM_IRQ_SET] = ti_dmsc_handle_rm_irq;
    s->msg_handler[TISCI_MSG_RM_IRQ_RELEASE] = ti_dmsc_handle_rm_irq;
    s->msg_handler[TISCI_MSG_RM_RING_CFG] = ti_dmsc_handle_rm_ring_cfg;
    ti_dmsc_navss_register(s);
    if (!ti_dmsc_auth_register(s, errp)) {
        return;
    }
    if (!ti_dmsc_otp_register(s, errp)) {
        return;
    }

    for (uint32_t i = 0; i < s->num_clients; i++) {
        if (!ti_sec_proxy_register_msg_cb(s->clients[i].sp,
                                          s->clients[i].rx_thread_id,
                                          ti_dmsc_sec_proxy_cb,
                                          &s->clients[i], errp)) {
            return;
        }
        ti_dmsc_client_credits(&s->clients[i]);
    }

    ti_dmsc_init_device_states(s);
    s->msmc_cache_size = s->soc_data->msmc_cache_default;

    /*
     * ti-dmsc is a pure QOM child with no bus/MMIO reset path. Register it
     * with the global reset container, so cold boot and system_reset both
     * requeue the DMSC boot notification.
     */
    qemu_register_resettable(OBJECT(dev));
    s->vm_change = qemu_add_vm_change_state_handler(ti_dmsc_vm_change, s);
}

static void ti_dmsc_init(Object *obj)
{
    TIDmscState *s = TI_DMSC(obj);

    qemu_mutex_init(&s->lock);
    s->bh = qemu_bh_new(ti_dmsc_bh, s);
    QTAILQ_INIT(&s->delayed);
    qdev_init_gpio_out_named(DEVICE(obj), s->r5_tcm_init, "r5-tcm-init",
                             TI_DMSC_MAX_R5);
    qdev_init_gpio_in_named(DEVICE(obj), ti_dmsc_fwl_exception,
                            "fwl-exception", TI_DMSC_FWL_EXC_LINES);
    object_property_add_uint32_ptr(obj, "fwl-exceptions", &s->fwl_exceptions,
                                   OBJ_PROP_FLAG_READ);
    ti_dmsc_r5_init_secmmr(s);
    s->num_rx_threads = 0;
    s->rx_thread_ids = NULL;
    s->num_tx_threads = 0;
    s->tx_thread_ids = NULL;
    s->num_secure_rx_threads = 0;
    s->secure_rx_threads = NULL;
    s->num_clients = 0;
    s->clients = NULL;

    /*
     * Legacy single-client defaults; machines pass normally thread arrays.
     */
    /* Legacy M4 response thread default: 16. */

    s->msg_words = TI_DMSC_MAX_WORDS;
    object_property_add_link(
        obj, "sec-proxy", TYPE_TI_SEC_PROXY, (Object **)&s->sec_proxy,
        qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    object_property_add_link(
        obj, "sec-proxy-mcu", TYPE_TI_SEC_PROXY,
        (Object **)&s->sec_proxy_mcu,
        qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    object_property_add_link(
        obj, "sec-proxy-boot", TYPE_TI_SEC_PROXY,
        (Object **)&s->sec_proxy_boot,
        qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    for (int i = 0; i < TI_DMSC_MAX_ROUTERS; i++) {
        g_autofree char *name = g_strdup_printf("intr-router%d", i);

        object_property_add_link(
            obj, name, TYPE_TI_K3_INTR, (Object **)&s->intr[i],
            qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    }
    for (int i = 0; i < TI_DMSC_MAX_INTA; i++) {
        g_autofree char *ia = g_strdup_printf("inta%d", i);

        object_property_add_link(
            obj, ia, TYPE_TI_K3_INTA, (Object **)&s->inta[i],
            qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    }
    for (int i = 0; i < TI_DMSC_MAX_NAVSS; i++) {
        g_autofree char *ra = g_strdup_printf("ringacc%d", i);

        object_property_add_link(
            obj, ra, TYPE_TI_K3_RINGACC, (Object **)&s->ringacc[i],
            qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    }
    ti_dmsc_navss_init(obj);
}

static void ti_dmsc_finalize(Object *obj)
{
    TIDmscState *s = TI_DMSC(obj);

    ti_dmsc_delayed_drop_all(s);
    g_free(s->overrides);
    g_free(s->override_spec);
    g_free((void *)s->rm_merged.ranges);
    if (s->vm_change) {
        qemu_del_vm_change_state_handler(s->vm_change);
        s->vm_change = NULL;
    }
    if (s->bh) {
        qemu_bh_delete(s->bh);
        s->bh = NULL;
    }
    ti_dmsc_cores_finalize(s);
    g_free(s->clients);
    s->clients = NULL;
    s->num_clients = 0;
    g_free(s->rx_thread_ids);
    s->rx_thread_ids = NULL;
    s->num_rx_threads = 0;
    g_free(s->tx_thread_ids);
    s->tx_thread_ids = NULL;
    s->num_tx_threads = 0;
    g_free(s->secure_rx_threads);
    g_free(s->quiet_secure_rx_threads);
    g_free(s->rx_thread_proxies);
    g_free(s->rx_thread_hosts);
    g_free(s->rx_thread_flags);
    s->rx_thread_hosts = NULL;
    s->num_rx_thread_hosts = 0;
    s->rx_thread_flags = NULL;
    s->num_rx_thread_flags = 0;
    g_free(s->mcu_secure_rx_threads);
    s->rx_thread_proxies = NULL;
    s->num_rx_thread_proxies = 0;
    s->mcu_secure_rx_threads = NULL;
    s->num_mcu_secure_rx_threads = 0;
    s->secure_rx_threads = NULL;
    s->num_secure_rx_threads = 0;
    g_free(s->dev_hw_state);
    g_free(s->dev_prog_state);
    g_free(s->dev_resets);
    g_free(s->dev_host_state);
    g_free(s->dev_excl);
    g_free(s->dev_flags);
    g_free(s->dev_ctx_loss);
    g_free(s->dev_was_on);
    g_free(s->psc_driven);
    g_free(s->clk_rate);
    g_free(s->clk_parent);
    g_free(s->clk_state);
    g_free(s->clk_allow);
    g_free(s->clk_out);
    g_free(s->clk_out_idx);
    g_free(s->clk_out_hz);
    g_free(s->clk_out_logged);
    g_free(s->clksel_logged);
    g_free(s->clk_link_idx);
    qemu_mutex_destroy(&s->lock);
}

static const Property ti_dmsc_props[] = {
    /* the J7 low-power modes (FW_CAPS, LPM messages), the PM board config */
    DEFINE_PROP_BOOL("lpm", TIDmscState, lpm, true),
    DEFINE_PROP_UINT8("lpm-mode", TIDmscState, lpm_mode,
                      TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF),
    DEFINE_PROP_UINT8("lpm-initiator", TIDmscState, lpm_initiator,
                      TISCI_J7_SUSPEND_INITIATOR_DEFAULT),
    DEFINE_PROP_UINT16("rx-thread", TIDmscState, rx_thread_id, 17),
    DEFINE_PROP_UINT16("tx-thread", TIDmscState, tx_thread_id, 16),
    DEFINE_PROP_ARRAY("rx-threads", TIDmscState, num_rx_threads, rx_thread_ids,
                      qdev_prop_uint16, uint16_t),
    DEFINE_PROP_ARRAY("tx-threads", TIDmscState, num_tx_threads, tx_thread_ids,
                      qdev_prop_uint16, uint16_t),
    DEFINE_PROP_ARRAY("quiet-secure-rx-threads", TIDmscState,
                      num_quiet_secure_rx_threads, quiet_secure_rx_threads,
                      qdev_prop_uint16, uint16_t),
    DEFINE_PROP_ARRAY("secure-rx-threads", TIDmscState, num_secure_rx_threads,
                      secure_rx_threads, qdev_prop_uint16, uint16_t),
    DEFINE_PROP_ARRAY("rx-thread-proxies", TIDmscState, num_rx_thread_proxies,
                      rx_thread_proxies, qdev_prop_uint8, uint8_t),
    DEFINE_PROP_UINT32("hfosc0-hz", TIDmscState, hfosc0_hz, 0),
    DEFINE_PROP_UINT32("hfosc1-hz", TIDmscState, hfosc1_hz, 0),
    DEFINE_PROP_ARRAY("rx-thread-hosts", TIDmscState, num_rx_thread_hosts,
                      rx_thread_hosts, qdev_prop_uint8, uint8_t),
    DEFINE_PROP_ARRAY("rx-thread-flags", TIDmscState, num_rx_thread_flags,
                      rx_thread_flags, qdev_prop_uint8, uint8_t),
    DEFINE_PROP_ARRAY("mcu-secure-rx-threads", TIDmscState,
                      num_mcu_secure_rx_threads, mcu_secure_rx_threads,
                      qdev_prop_uint16, uint16_t),
    DEFINE_PROP_UINT16("boot-notify-thread", TIDmscState, boot_notify_thread,
                       0),
    DEFINE_PROP_ARRAY("rx-thread-depths", TIDmscState, num_rx_thread_depths,
                      rx_thread_depths, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_UINT64("m4-cpu-id", TIDmscState, m4_cpu_id, 0),
    DEFINE_PROP_UINT64("a53-cpu-id-base", TIDmscState, a53_cpu_id_base, 0),
    DEFINE_PROP_STRING("soc", TIDmscState, soc),
    DEFINE_PROP_UINT16("fw-revision", TIDmscState, fw_revision, 0),
    DEFINE_PROP_UINT8("abi-major", TIDmscState, abi_major, 4),
    DEFINE_PROP_UINT8("abi-minor", TIDmscState, abi_minor, 0),
    DEFINE_PROP_STRING("fw-description", TIDmscState, fw_description),
    DEFINE_PROP_STRING("rm-ranges", TIDmscState, rm_ranges_spec),
    DEFINE_PROP_STRING("rm-host-alias", TIDmscState, rm_alias_spec),
    DEFINE_PROP_BOOL("mcu-r5f0-cpu", TIDmscState, r5_mcu0_cpu, false),
    /* QEMU stands in for TI's R5 SPL: its clock settings at reset exit */
    DEFINE_PROP_BOOL("spl-clocks", TIDmscState, spl_clocks, false),
    DEFINE_PROP_UINT32("r5-cpu-first", TIDmscState, r5_cpu_first, 0),
    DEFINE_PROP_UINT32("r5-cpus", TIDmscState, r5_cpus, 0),
    DEFINE_PROP_UINT32("r5-lockstep-en", TIDmscState, r5_lockstep_en, 0),
    DEFINE_PROP_UINT8("device-type", TIDmscState, device_type,
                      TI_DMSC_DEV_TYPE_GP),
    DEFINE_PROP_STRING("smpkh", TIDmscState, smpkh_hex),
    DEFINE_PROP_BOOL("smpkh-spki", TIDmscState, smpkh_spki, false),
    DEFINE_PROP_STRING("ext-otp", TIDmscState, ext_otp_hex),
    DEFINE_PROP_UINT32("swrev-sbl", TIDmscState, swrev_sbl, 1),
    DEFINE_PROP_UINT32("swrev-brdcfg", TIDmscState, swrev_brdcfg, 1),
    DEFINE_PROP_INT32("keycnt", TIDmscState, keycnt, -1),
    DEFINE_PROP_INT32("keyrev", TIDmscState, keyrev, -1),
    DEFINE_PROP_UINT32("swrev-sysfw", TIDmscState, swrev_sysfw, 1),
    DEFINE_PROP_BOOL("auth-strict", TIDmscState, auth_strict, true),
    DEFINE_PROP_STRING("bmpkh", TIDmscState, bmpkh_hex),
    DEFINE_PROP_STRING("smek", TIDmscState, smek_hex),
    DEFINE_PROP_STRING("bmek", TIDmscState, bmek_hex),
    DEFINE_PROP_STRING("kek", TIDmscState, kek_hex),
    DEFINE_PROP_STRING("soc-uid", TIDmscState, soc_uid_hex),
    /* QEMU stands in for the boot chain that brings the security board
     * configuration: TI's defaults from reset (ti-dmsc-otp.c) */
    DEFINE_PROP_BOOL("sec-bcfg-standin", TIDmscState, sec_bcfg_standin, true),
    /* the same for the RM board configuration: off = no RM service
     * until BOARD_CONFIG_RM */
    DEFINE_PROP_BOOL("rm-bcfg-standin", TIDmscState, rm_bcfg_standin, true),
    DEFINE_PROP_BOOL("fwl-boot", TIDmscState, fwl_boot, true),
    DEFINE_PROP_LINK("auth-memory-mcu", TIDmscState, auth_mem_mcu,
                     TYPE_MEMORY_REGION, MemoryRegion *),
};

/*
 * Requests committed on the secure proxy wait in their client's queue
 * until the bottom half runs: the oldest is migrated in the client's
 * version 1 fields (pending, pending_words, pending_nwords), the others,
 * if any, in the subsection "ti-dmsc/client/queue", and post_load
 * schedules the bottom half again. The secure proxy migrates its credit
 * counts itself. The once-only LOG_UNIMP bitmap and the realize-time
 * handler table are not state.
 */
static int ti_dmsc_client_pre_save(void *opaque)
{
    TIDmscClient *c = opaque;

    c->pending = c->queue_count > 0;
    memcpy(c->pending_words, c->queue_words[0], sizeof(c->pending_words));
    c->pending_nwords = c->queue_nwords[0];
    return 0;
}

static int ti_dmsc_client_pre_load(void *opaque)
{
    TIDmscClient *c = opaque;

    c->queue_count = 0;     /* stays 0 without the subsection */
    return 0;
}

static int ti_dmsc_client_post_load(void *opaque, int version_id)
{
    TIDmscClient *c = opaque;

    if (c->pending_nwords > TI_DMSC_MAX_WORDS ||
        c->queue_count > c->queue_depth) {
        return -EINVAL;
    }
    for (uint32_t i = 0; i < c->queue_count; i++) {
        if (c->queue_nwords[i] > TI_DMSC_MAX_WORDS) {
            return -EINVAL;
        }
    }
    if (!c->queue_count) {
        memset(c->queue_words, 0, sizeof(c->queue_words));
        memset(c->queue_nwords, 0, sizeof(c->queue_nwords));
        if (c->pending) {
            c->queue_count = 1;
        }
    }
    /* The oldest request is the version 1 fields' in any case. */
    memcpy(c->queue_words[0], c->pending_words, sizeof(c->pending_words));
    c->queue_nwords[0] = c->pending_nwords;
    return 0;
}

static bool ti_dmsc_client_queue_needed(void *opaque)
{
    TIDmscClient *c = opaque;

    return c->queue_count > 1;
}

static const VMStateDescription vmstate_ti_dmsc_client_queue = {
    .name = "ti-dmsc/client/queue",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_client_queue_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(queue_count, TIDmscClient),
        VMSTATE_UINT32_2DARRAY(queue_words, TIDmscClient, TI_DMSC_QUEUE_MAX,
                               TI_DMSC_MAX_WORDS),
        VMSTATE_UINT32_ARRAY(queue_nwords, TIDmscClient, TI_DMSC_QUEUE_MAX),
        VMSTATE_END_OF_LIST()
    },
};

static int ti_dmsc_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;
    bool pending = false;

    for (uint32_t i = 0; i < s->num_clients; i++) {
        pending |= s->clients[i].queue_count > 0;
    }
    if (pending) {
        qemu_bh_schedule(s->bh);
    }
    return 0;
}

static const VMStateDescription vmstate_ti_dmsc_client = {
    .name = "ti-dmsc/client",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_save = ti_dmsc_client_pre_save,
    .pre_load = ti_dmsc_client_pre_load,
    .post_load = ti_dmsc_client_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(pending, TIDmscClient),
        VMSTATE_UINT32_ARRAY(pending_words, TIDmscClient, TI_DMSC_MAX_WORDS),
        VMSTATE_UINT32(pending_nwords, TIDmscClient),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_dmsc_client_queue,
        NULL
    },
};

/*
 * The clock outputs' rates (J784S4): not derived from the clock table when
 * an output kept its rate for a source not modelled. The inputs save their
 * own value (VMSTATE_CLOCK), so post_load only stores, without propagating.
 */
static bool ti_dmsc_clk_out_needed(void *opaque)
{
    return ((TIDmscState *)opaque)->vm_num_clk_outs > 0;
}

static int ti_dmsc_clk_out_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;

    for (uint32_t i = 0; i < s->vm_num_clk_outs; i++) {
        clock_set_hz(s->clk_out[i], s->clk_out_hz[i]);
    }
    return 0;
}

static const VMStateDescription vmstate_ti_dmsc_clk_out = {
    .name = "ti-dmsc/clk-out",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_clk_out_needed,
    .post_load = ti_dmsc_clk_out_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(vm_num_clk_outs, TIDmscState),
        VMSTATE_VARRAY_UINT32(clk_out_hz, TIDmscState, vm_num_clk_outs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_clk_allow_needed(void *opaque)
{
    TIDmscState *s = opaque;

    for (uint32_t i = 0; i < s->vm_num_clocks; i++) {
        if (s->clk_allow[i]) {
            return true;
        }
    }
    return false;
}

/* The clocks' TISCI_MSG_FLAG_CLOCK_ALLOW_FREQ_CHANGE, once one has it. */
static const VMStateDescription vmstate_ti_dmsc_clk_allow = {
    .name = "ti-dmsc/clk-allow",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_clk_allow_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(vm_num_clocks, TIDmscState),
        VMSTATE_VARRAY_UINT32(clk_allow, TIDmscState, vm_num_clocks, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_lpm_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->lpm_ctx_addr || s->lpm_ctx_size;
}

static bool ti_dmsc_lpm_state_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->lpm_irq_count || s->lpm_resuming || s->lpm_blob_len ||
           s->lpm_next != TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED ||
           s->lpm_entered != TISCI_MSG_VALUE_SLEEP_MODE_NOT_SELECTED;
}

static const VMStateDescription vmstate_ti_dmsc_lpm_state = {
    .name = "ti-dmsc/lpm/state",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_lpm_state_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(lpm_mode, TIDmscState),
        VMSTATE_UINT8(lpm_initiator, TIDmscState),
        VMSTATE_UINT8(lpm_next, TIDmscState),
        VMSTATE_UINT8(lpm_entered, TIDmscState),
        VMSTATE_UINT8(lpm_proc_id, TIDmscState),
        VMSTATE_UINT64(lpm_core_resume, TIDmscState),
        VMSTATE_BOOL(lpm_resuming, TIDmscState),
        VMSTATE_UINT32(lpm_blob_len, TIDmscState),
        VMSTATE_UINT32(lpm_irq_count, TIDmscState),
        VMSTATE_UINT32_2DARRAY(lpm_irq_words, TIDmscState,
                               TI_DMSC_LPM_IRQ_MAX, TI_DMSC_LPM_IRQ_WORDS),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_dmsc_lpm = {
    .name = "ti-dmsc/lpm",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_lpm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(lpm_ctx_addr, TIDmscState),
        VMSTATE_UINT32(lpm_ctx_size, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_msmc_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->msmc_cache_size != s->soc_data->msmc_cache_default;
}

static const VMStateDescription vmstate_ti_dmsc_msmc = {
    .name = "ti-dmsc/msmc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_msmc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(msmc_cache_size, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_trace_cfg_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->trace_dst_enables || s->trace_src_enables;
}

static const VMStateDescription vmstate_ti_dmsc_trace_cfg = {
    .name = "ti-dmsc/trace-cfg",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_trace_cfg_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(trace_dst_enables, TIDmscState),
        VMSTATE_UINT16(trace_src_enables, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/* The RM board configuration's state where it is not the reset's */
static bool ti_dmsc_rm_bcfg_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->rm_bcfg_in != s->rm_bcfg_standin;
}

static const VMStateDescription vmstate_ti_dmsc_rm_bcfg = {
    .name = "ti-dmsc/rm-bcfg",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_rm_bcfg_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(rm_bcfg_in, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/* sec_handover_cfg's sender, when a board configuration named one */
static bool ti_dmsc_sec_handover_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->sec_handover_sender != 0;
}

static const VMStateDescription vmstate_ti_dmsc_sec_handover = {
    .name = "ti-dmsc/sec-handover",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_sec_handover_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(sec_handover_sender, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_proc_acl_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return !buffer_is_zero(s->proc_acl, sizeof(s->proc_acl));
}

static const VMStateDescription vmstate_ti_dmsc_proc_acl = {
    .name = "ti-dmsc/proc-acl",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_proc_acl_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_2DARRAY(proc_acl, TIDmscState, 32, 5),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * The extended OTP (rows, their power-on MMR copy, locks), the
 * revisions WRITE_SWREV and WRITE_KEYREV raise, and what the security
 * board configuration set. Sent when the device has OTP services (HS) or
 * a board configuration came by message; a GP machine's stand-in or ROM
 * values are the destination's reset state already.
 */
static bool ti_dmsc_otp_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->device_type != TI_DMSC_DEV_TYPE_GP || s->sec_bcfg_state == 2 ||
           s->otp_warm_next;
}

static const VMStateDescription vmstate_ti_dmsc_otp = {
    .name = "ti-dmsc/otp",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_otp_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(otp_row, TIDmscState, 42),
        VMSTATE_UINT32_ARRAY(otp_mmr, TIDmscState, 32),
        VMSTATE_BOOL(otp_warm_next, TIDmscState),
        VMSTATE_UINT8_ARRAY(otp_wlock, TIDmscState, 42),
        VMSTATE_UINT8_ARRAY(otp_rlock, TIDmscState, 42),
        VMSTATE_BOOL(otp_soft_lock, TIDmscState),
        VMSTATE_UINT32(swrev_sbl, TIDmscState),
        VMSTATE_UINT32(swrev_sysfw, TIDmscState),
        VMSTATE_UINT32(swrev_brdcfg, TIDmscState),
        VMSTATE_INT32(keyrev, TIDmscState),
        VMSTATE_UINT8(sec_bcfg_state, TIDmscState),
        VMSTATE_UINT8_ARRAY(otp_host, TIDmscState, 32),
        VMSTATE_UINT8_ARRAY(otp_perms, TIDmscState, 32),
        VMSTATE_UINT8(otp_write_host, TIDmscState),
        VMSTATE_UINT8_ARRAY(dkek_hosts, TIDmscState, 4),
        VMSTATE_UINT8(dkek_export, TIDmscState),
        VMSTATE_UINT16(dkek_owner, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_psil_regs_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->psil_reg_count != 0;
}

static int ti_dmsc_psil_regs_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;

    return s->psil_reg_count > TI_DMSC_PSIL_REGS ? -EINVAL : 0;
}

static const VMStateDescription vmstate_ti_dmsc_psil_regs = {
    .name = "ti-dmsc/psil-regs",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_psil_regs_needed,
    .post_load = ti_dmsc_psil_regs_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_ARRAY(psil_reg_key, TIDmscState, TI_DMSC_PSIL_REGS),
        VMSTATE_UINT32_ARRAY(psil_reg_val, TIDmscState, TI_DMSC_PSIL_REGS),
        VMSTATE_UINT32(psil_reg_count, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_flow_dlg_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->flow_dlg_count != 0;
}

static int ti_dmsc_flow_dlg_post_load(void *opaque, int version_id)
{
    TIDmscState *s = opaque;

    return s->flow_dlg_count > TI_DMSC_FLOW_DELEGATES ? -EINVAL : 0;
}

static const VMStateDescription vmstate_ti_dmsc_flow_dlg = {
    .name = "ti-dmsc/flow-delegates",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_flow_dlg_needed,
    .post_load = ti_dmsc_flow_dlg_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(flow_dlg_key, TIDmscState,
                             TI_DMSC_FLOW_DELEGATES),
        VMSTATE_UINT8_ARRAY(flow_dlg_host, TIDmscState,
                            TI_DMSC_FLOW_DELEGATES),
        VMSTATE_UINT32(flow_dlg_count, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_fwl_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->fwl_regs != NULL;
}

static int ti_dmsc_fwl_post_load(void *opaque, int version_id)
{
    ti_dmsc_fwl_notify(opaque, -1);
    return 0;
}

static const VMStateDescription vmstate_ti_dmsc_fwl = {
    .name = "ti-dmsc/fwl",
    .version_id = 2,
    .minimum_version_id = 2,
    .needed = ti_dmsc_fwl_needed,
    .post_load = ti_dmsc_fwl_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(fwl_num_words, TIDmscState),
        VMSTATE_VARRAY_UINT32(fwl_regs, TIDmscState, fwl_num_words, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_UINT32_EQUAL(fwl_num_regions, TIDmscState),
        VMSTATE_VARRAY_UINT32(fwl_owner, TIDmscState, fwl_num_regions, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_BOOL(fwl_ctrl_read, TIDmscState),
        VMSTATE_UINT32(fwl_exceptions, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/* Each host's device states, claims, flags and context losses (J784S4) */
static bool ti_dmsc_dev_hosts_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->soc_data && s->soc_data->devices;
}

static const VMStateDescription vmstate_ti_dmsc_dev_hosts = {
    .name = TYPE_TI_DMSC "/dev-hosts",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_dev_hosts_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(vm_num_dev_hosts, TIDmscState),
        VMSTATE_VARRAY_UINT32(dev_host_state, TIDmscState, vm_num_dev_hosts,
                              0, vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(dev_excl, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(dev_flags, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint16, uint16_t),
        VMSTATE_VARRAY_UINT32(dev_ctx_loss, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_VARRAY_UINT32(dev_was_on, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_psc_hold_needed(void *opaque)
{
    TIDmscState *s = opaque;

    return s->psc_devs != NULL;
}

static const VMStateDescription vmstate_ti_dmsc_psc_hold = {
    .name = TYPE_TI_DMSC "/psc-hold",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_psc_hold_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_2DARRAY(psc_hold, TIDmscState, 3, TI_K3_PSC_MAX_LPSC),
        VMSTATE_BOOL(psc_synced, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_dmsc_hfosc0_needed(void *opaque)
{
    return ((TIDmscState *)opaque)->hfosc0_stopped;
}

static const VMStateDescription vmstate_ti_dmsc_hfosc0 = {
    .name = TYPE_TI_DMSC "/hfosc0",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dmsc_hfosc0_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(hfosc0_stopped, TIDmscState),
        VMSTATE_END_OF_LIST()
    },
};

/* without ti-dmsc/otp no warm reset was pending (ti_dmsc_otp_needed()) */
static int ti_dmsc_pre_load(void *opaque)
{
    TIDmscState *s = opaque;

    s->otp_warm_next = false;
    return 0;
}

static const VMStateDescription vmstate_ti_dmsc = {
    .name = TYPE_TI_DMSC,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = ti_dmsc_pre_load,
    .post_load = ti_dmsc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(vm_num_devs, TIDmscState),
        VMSTATE_UINT32_EQUAL(vm_num_clocks, TIDmscState),
        VMSTATE_UINT32_EQUAL(num_clients, TIDmscState),
        VMSTATE_VARRAY_UINT32(dev_hw_state, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(dev_prog_state, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(dev_resets, TIDmscState, vm_num_devs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_VARRAY_UINT32(clk_rate, TIDmscState, vm_num_clocks, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(clk_parent, TIDmscState, vm_num_clocks, 0,
                              vmstate_info_uint16, uint16_t),
        VMSTATE_VARRAY_UINT32(clk_state, TIDmscState, vm_num_clocks, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(clients, TIDmscState,
                                             num_clients,
                                             vmstate_ti_dmsc_client,
                                             TIDmscClient),
        VMSTATE_BOOL(m4_running, TIDmscState),
        VMSTATE_UINT64_SUB_ARRAY(proc_bootvector, TIDmscState, 0, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_dmsc_clk_out,
        &vmstate_ti_dmsc_cores,
        &vmstate_ti_dmsc_lpm,
        &vmstate_ti_dmsc_lpm_state,
        &vmstate_ti_dmsc_r5,
        &vmstate_ti_dmsc_msmc,
        &vmstate_ti_dmsc_psil_regs,
        &vmstate_ti_dmsc_flow_dlg,
        &vmstate_ti_dmsc_trace_cfg,
        &vmstate_ti_dmsc_fwl,
        &vmstate_ti_dmsc_dev_hosts,
        &vmstate_ti_dmsc_psc_hold,
        &vmstate_ti_dmsc_clk_allow,
        &vmstate_ti_dmsc_proc_acl,
        &vmstate_ti_dmsc_otp,
        &vmstate_ti_dmsc_hfosc0,
        &vmstate_ti_dmsc_rm_bcfg,
        &vmstate_ti_dmsc_sec_handover,
        NULL
    },
};

static void ti_dmsc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_dmsc_realize;
    rc->phases.hold = ti_dmsc_reset_hold;
    rc->phases.exit = ti_dmsc_reset_exit;
    device_class_set_props(dc, ti_dmsc_props);
    dc->vmsd = &vmstate_ti_dmsc;
    object_class_property_add_str(klass, "tisci-override",
                                  ti_dmsc_get_override, ti_dmsc_set_override);
    object_class_property_set_description(klass, "tisci-override",
        "Per message type: TYPE:ack|nak|drop|delay=US|none, separated by "
        "',', ';' or spaces; TYPE a number or a name (VERSION)");
}

static const TypeInfo ti_dmsc_info = {
    .name = TYPE_TI_DMSC,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(TIDmscState),
    .instance_init = ti_dmsc_init,
    .instance_finalize = ti_dmsc_finalize,
    .class_init = ti_dmsc_class_init,
};

static void ti_dmsc_types(void)
{
    type_register_static(&ti_dmsc_info);
}

type_init(ti_dmsc_types)
