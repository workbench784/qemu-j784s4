/*
 * Bosch M_CAN (CAN FD) controller core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/can/m_can.c for provenance and limits.
 */

#ifndef HW_NET_CAN_M_CAN_H
#define HW_NET_CAN_M_CAN_H

#include "hw/core/sysbus.h"
#include "net/can_emu.h"
#include "qom/object.h"

#define TYPE_M_CAN "m_can"
OBJECT_DECLARE_SIMPLE_TYPE(MCanState, M_CAN)

/* Register window: 0x000-0x0FC plus 64 reserved words (dt reg size). */
#define M_CAN_REG_SIZE      0x200
#define M_CAN_NUM_REGS      (M_CAN_REG_SIZE / 4)
/* J784S4: 4352 words of message RAM (TRM SPRUJ52E 12.4.4.3.10.1). */
#define M_CAN_MRAM_DEFAULT  17408

/* Error states for m_can_set_error_state(), same values as CanBusErrorState */
typedef enum MCanErrorState {
    M_CAN_ERR_ACTIVE,
    M_CAN_ERR_WARNING,
    M_CAN_ERR_PASSIVE,
    M_CAN_ERR_BUS_OFF,
} MCanErrorState;

/* Source of the external timestamp (TSCC.TSS = 2), from a wrapper. */
typedef uint16_t (*MCanExtTsFn)(void *opaque);

struct MCanState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;     /* sysbus MMIO 0: registers */
    MemoryRegion mram_mr;   /* sysbus MMIO 1: message RAM window */
    /*
     * The message RAM itself (at 0 in mram_mr), RAM so that an ECC
     * aggregator can bind its wrapper to it (ti_k3_ecc_aggr_set_ram());
     * the core's own accesses go through mram_as, so they meet that
     * wrapper's injected errors as the host's do.
     */
    MemoryRegion mram_ram;
    AddressSpace mram_as;
    bool mram_core_access;  /* a core (Rx/Tx handler) access under way */
    qemu_irq irq[2];        /* m_can_int0, m_can_int1 */
    /*
     * Extension interface (TRM SPRUJ52E 12.4.4.3.2.2), named GPIO outputs,
     * single pulses: "fe" 0-2 the filter event pins (SFID2/EFID2[8:6] of a
     * matching SFEC/EFEC = 111 filter, after the frame is stored; all
     * pins of the code rise, then all fall), "tx-dma" 0-2 a Tx Buffer 0-2
     * transmitted (after TXBTO and the Tx event element; TX DMA channels
     * [31:3] not supported, 12.4.4.1.2). A receiver latches the rise.
     */
    qemu_irq fe[3];
    qemu_irq tx_dma[3];
    /*
     * Clock stop handshake with the wrapper (TRM SPRUJ52E 12.4.4.3.3.8):
     * named GPIO input "clkstop-req" (level: the clock stop request
     * input, CCCR.CSR reads 1 while it is high), output "clkstop-ack"
     * (level: the clock stop acknowledge, high once INIT is set after the
     * pending requests and with the bus idle; low once the request is
     * removed). Output "rx-dominant": a pulse for each dominant level seen
     * on the RX pin (a frame's start of frame, another node holding the
     * bus dominant), in any mode but loopback, for a wakeup detector.
     * Input "suspend" (level): debug suspend, the read auto-clear of
     * ECR.CEL and PSR.LEC/DLEC/RESI/RBRS/RFDF/PXE disabled while high.
     */
    qemu_irq clkstop_ack_out;
    qemu_irq rx_dominant;
    bool clkstop_req;
    bool clkstop_ack;
    bool suspend;

    CanBusClientState bus_client;
    CanBusState *canbus;

    uint32_t regs[M_CAN_NUM_REGS];
    uint32_t *mram;
    uint32_t mram_words;

    /* TX FIFO put/get (buffer numbers), TX event FIFO put/get/fill */
    uint8_t txf_put;
    uint8_t txf_get;
    uint8_t tef_put;
    uint8_t tef_get;
    uint8_t tef_fill;
    /* RX FIFO 0/1 put/get/fill */
    uint8_t rxf_put[2];
    uint8_t rxf_get[2];
    uint8_t rxf_fill[2];
    /* QEMU_CLOCK_VIRTUAL ns at which the internal TSCV was 0 */
    int64_t ts_base_ns;
    /* timing=bitrate: QEMU_CLOCK_VIRTUAL ns at which the bus is free */
    int64_t tx_free_ns;
    QEMUTimer *tx_timer;
    bool bitrate_timing;
    /* an FD receiver destroyed our frame in its data phase */
    bool data_phase_destroyed;
    /* timing=bitrate: until when this node receives (PSR.ACT = 10) */
    int64_t rx_busy_ns;
    /*
     * Two senders of one arbitration field (m_can_tie_start()): the
     * outcome for the next m_can_tx_one() (CAN_BUS_TIE_*, M_CAN_TIE_NONE
     * none) and whether the next frame received is the other sender's.
     * Both live only within one virtual instant, so they are not migrated.
     */
    int8_t tie;
    bool tie_rx_drop;
    /* IR.TSW: QEMU_CLOCK_VIRTUAL timer at the next wrap (TSCC.TSS = 1) */
    QEMUTimer *tsw_timer;
    /*
     * Timeout counter: while toc_running it counts down from toc_val at
     * toc_base_ns (QEMU_CLOCK_VIRTUAL) in TCP + 1 bit times; toc_timer
     * fires when it reaches 0.
     */
    QEMUTimer *toc_timer;
    int64_t toc_base_ns;
    uint32_t toc_val;
    bool toc_running;
    /* error counters behind ECR (REC up to 128: RP; TEC up to 256) */
    uint16_t tec;
    uint16_t rec;
    /*
     * Bus_Off recovery (PSR.BO with CCCR.INIT cleared): boff_seq
     * sequences of 11 recessive bits monitored so far; boff_timer fires
     * at the end of the next one (m_can_boff_timer()).
     */
    QEMUTimer *boff_timer;
    uint8_t boff_seq;
    /*
     * QEMU-only back-pressure (rx-hold=on): the Tx buffer under way
     * was held because every receiver that takes it is full (tx_held),
     * since QEMU_CLOCK_VIRTUAL tx_held_since (-1: not held). Neither is
     * migrated: the migrated tx_timer tries again and recomputes them.
     * rx_probe: m_can_rx_room() filtering, which must not touch the RAM's
     * ECC wrapper or IR.
     */
    bool tx_held;
    int64_t tx_held_since;
    bool rx_probe;
    /* functions logged once under -d unimp (bit per M_CAN_UNIMP_*) */
    uint32_t unimp_logged;

    MCanExtTsFn ext_ts_fn;
    void *ext_ts_opaque;

    /* properties */
    uint32_t crel;
    uint32_t mram_size;
    uint32_t cclk_hz;
    bool no_ack_error;
    bool force_ack;
    bool rx_hold;
    uint32_t rx_hold_max_ms;
    char *timing;
};

/*
 * Set the controller's fault confinement state and error counters, as
 * if bus errors had brought it there: ECR, PSR.EW/EP/BO and IR.EW/EP/BO
 * on a change; bus-off also sets CCCR.INIT (Bosch). The hook for a host
 * bridge's error injection or an error property.
 */
void m_can_set_error_state(MCanState *s, MCanErrorState st,
                           uint8_t tec, uint8_t rec);

/* The external counter wrapped (IR.TSW with TSCC.TSS = 2) */
void m_can_ext_ts_wrapped(MCanState *s);

/* Called by a wrapper that owns the external timestamp counter. */
void m_can_set_ext_ts_source(MCanState *s, MCanExtTsFn fn, void *opaque);

/*
 * The message RAM's ECC wrapper detected an error on an access (its side
 * band signal, from the wrapper's aggregator, RAM 0): an uncorrected one
 * (@ded) met by the core's own read gives IR.BEU and CCCR.INIT (workbook
 * MCAN_CORE_IR[21]; TRM SPRUJ52E 12.4.4.3.3.1 lists an uncorrected
 * Message RAM bit error among the causes that set INIT). A corrected
 * one has no core flag (MCAN_CORE_IR[20] reserved).
 */
void m_can_ram_ecc_error(MCanState *s, bool ded);

/*
 * The wrapper's read-modify-write that clears CCCR.INIT (the automatic
 * wakeup of TRM SPRUJ52E 12.4.4.3.3.8.3), as a host write of CCCR with
 * INIT = 0 and the other bits as they read.
 */
void m_can_clear_init(MCanState *s);

/* Connect to a can-bus after realize (a SoC wiring a machine property). */
int m_can_connect_to_bus(MCanState *s, CanBusState *bus);

#endif
