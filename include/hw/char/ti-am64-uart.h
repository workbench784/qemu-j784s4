/*
 * TI AM64x UART emulation
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_SERIAL_TI_AM64_H
#define HW_SERIAL_TI_AM64_H

#include "hw/char/serial.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/core/irq.h"

#define TYPE_AM64_UART "ti-am64-uart"
OBJECT_DECLARE_SIMPLE_TYPE(AM64Uart, AM64_UART)

struct AM64Uart {
    SysBusDevice parent;

    SerialState serial;

    uint8_t regshift;

    /*
     * "ti-regs": TI's register bank beside the 16550 core, as on the
     * J784S4 (TRM SPRUJ52 UART registers): the configuration mode B bank
     * behind LCR = 0xBF (EFR, XON1/2, XOFF1/2), TCR/TLR, MCR[7:5] and
     * IER[7:4], and the registers from 0x20 up that TI's 8250_omap uses;
     * the FIFOs are 64 bytes deep, the region 512 bytes. Off: the AM64x
     * RFC's plain core.
     */
    bool ti_regs;
    uint8_t efr;
    uint8_t xon1, xon2, xoff1, xoff2;
    uint8_t tcr, tlr;
    uint8_t mcr_hi;         /* MCR[7:5], kept beside the core's MCR[4:0] */
    uint8_t ier_hi;         /* IER[7:4], kept beside the core's IER[3:0] */
    uint8_t regs[64];       /* plain read/write registers from 0x20 up */
    uint8_t fcr;            /* last FCR write (FCR is write-only) */
    /*
     * Flow control (TRM SPRUJ52E 12.1.6.3.8.1.3.2-3): the RX FIFO passed
     * TCR's halt level and has not yet come down to its restore level
     * (auto-RTS: RTS inactive; EFR[3:2]: XOFF sent, XON owed).
     */
    bool rx_halted;
    bool xoff_sent;
    bool tx_xoff;           /* XOFF received (EFR[1:0]): transmitter off */
    /*
     * MCR[4] loopback with the FIFO on and "rx-overrun" off: the next
     * character waits in the TX FIFO while the RX FIFO is full (L2).
     */
    bool loop_held;
    /*
     * QOM "cts", "dsr", "dcd", "ri": the modem inputs, true = active (pin
     * low); inactive at start, as MSR's reset value 0 says. A chardev with
     * modem lines of its own (a host serial port) drives them instead.
     */
    bool cts, dsr, dcd, ri;
    /*
     * "modem-full": the instance has the extended modem signals DSR*, DCD*,
     * RI* and DTR* (TRM 12.1.6.1.1: only the MAIN domain instances have
     * them). Off: those three inputs read inactive whatever drives them
     * and there is no "dtr-n" output; CTS* and RTS* stay.
     */
    bool modem_full;
    uint8_t modem_in;       /* the four inputs as last seen, MSR[7:4] >> 4 */
    /*
     * "tx-pacing": a character takes its time on the line (frame bits x
     * bit time, plus TIMEGUARD) before it reaches the chardev or the
     * loopback, and LSR TX_SR_E is 0 meanwhile. Off: sent at once.
     */
    bool tx_pacing;
    /*
     * "rx-overrun": the far end doesn't wait: it sends one character per
     * character time (host time), and one that finds the RX FIFO or RHR
     * full, or the receiver off, is lost. Off: the chardev keeps what the
     * receiver can't take, so nothing typed or pasted is lost.
     */
    bool rx_overrun;
    QEMUTimer *rx_timer;    /* rx-overrun: the next character time */
    int64_t rx_next;        /* QEMU_CLOCK_VIRTUAL_RT ns */
    uint64_t bit_ns;        /* one bit time on the line */
    uint32_t flow_logged;   /* functions logged once as LOG_UNIMP */
    QEMUTimer *timeout_timer;   /* EFR2[6] periodic RX timeout */
    QEMUTimer *dir_timer;   /* RS-485: end of the 3-bit guard band */
    int64_t dir_guard_end;  /* its QEMU_CLOCK_VIRTUAL ns, -1 while sending */
    QEMUTimer *rts_timer;   /* auto-RTS: end of the HALT deassert delay */
    int64_t rts_halt_end;   /* its QEMU_CLOCK_VIRTUAL ns, 0 when none */
    QEMUBH *tx_bh;          /* restart the transmitter outside RX paths */

    /*
     * TI's interrupts and pins beyond the 16550 core (TRM SPRUJ52E
     * 12.1.6.3.5, workbook sheet 243_UART0):
     */
    IRQState core_irq;      /* serial.c's interrupt line, ORed below */
    bool core_level;
    qemu_irq irq;           /* USART_x_INT to the interrupt controller */
    qemu_irq dma_req[2];    /* USART_x_EVT0/EVT1 (UART_nDMA_REQ[0], [1]) */
    qemu_irq rts_pin;       /* RTS* (or RS-485 DIR) pin level, 1 = high */
    qemu_irq dtr_pin;       /* DTR* pin level, 1 = high (inactive) */
    qemu_irq sd_pin;        /* IrDA SD/MODE pin level, 1 = high (ACREG[6] = 0) */
    /*
     * The LPSC's clock stop request (GPIO in "clkstop-req") and its
     * acknowledge (GPIO out "clkstop-ack"), as SYSC.IDLEMODE says.
     */
    qemu_irq clkstop_ack;
    bool cs_req;            /* the request, as last driven */
    bool cs_ack;            /* acknowledged, until the request drops */
    bool xoff_pending;      /* IIR 0x10: XOFF received, until XON */
    bool spec_pending;      /* IIR 0x10: special character, until IIR read */
    uint8_t modem_pending;  /* IIR 0x20: CTS*, RTS*, DSR* went inactive */
    int16_t seq_held;       /* EFR[1:0] = 3: XON1/XOFF1 waiting, or -1 */
    uint8_t ab_state;       /* MDR1 = 2: autobaud AT detection state */
    uint8_t uasr;           /* UASR, set by the autobaud detection */
    uint8_t ir_wo[4];       /* TXFLL, TXFLH, RXFLL, RXFLH (write-only) */
    /*
     * IrDA and CIR (MDR1 = 1, 4, 5, 6; TRM SPRUJ52E 12.1.6.3.8.3, .4):
     * the IR transmitter's byte in the shift register (ir_timer runs its
     * line time), the frame it belongs to, the receiver of MCR[4]
     * loopback frames and the 8-entry status FIFO.
     */
    QEMUTimer *ir_timer;
    uint64_t ir_tx_tags;    /* EOT tags of the TX FIFO, bit 0 = next out */
    uint64_t ir_rx_tags;    /* frames' last bytes in the RX FIFO, bit 0 = RHR */
    uint16_t ir_tx_cnt;     /* bytes of the frame being sent */
    uint16_t ir_rx_cnt;     /* bytes of the frame being received, stored */
    uint16_t ir_sts[8];     /* status FIFO: length [11:0], SFLSR[4:1] [15:12] */
    uint8_t ir_sts_rd, ir_sts_num;
    uint8_t ir_rx_flags;    /* SFLSR error bits of the frame being received */
    uint8_t ir_tsr;         /* the IR shift register */
    uint8_t ir_pend;        /* latched IIR_IRDA/_CIR [2] (CIR), [3], [5], [7] */
    bool ir_tx_busy;        /* ir_timer runs for ir_tsr */
    bool ir_tx_open;        /* a frame is under way */
    bool ir_tx_last;        /* ir_tsr closes the frame */
    bool ir_tx_halt;        /* underrun: halted until RESUME is read */
    bool ir_sct_go;         /* ACREG[2] SCTX_EN written (MDR1[5] SCT) */
    bool ir_abort;          /* ACREG[1]: abort after the byte under way */
    bool ir_sip;            /* ACREG[3] SEND_SIP until the frame's end */
    bool ir_rx_open, ir_rx_drop;    /* receiving a frame; dropping its rest */
    bool ir_rx_halt;        /* RX overrun: halted until RESUME is read */
    bool ir_lsr_last_ack;   /* LSR[5] RX_LAST_BYTE seen by an LSR read */
    bool cir_rx_on;         /* CIR receiver started (a 1 seen), not stopped */
    bool cir_lsr_stop;      /* LSR_CIR[5] RX_STOP, until one LSR read */
    uint8_t cir_acc;        /* CIR bits received for the next byte */
    uint8_t cir_nbits;      /* how many of them (0-7) */
    uint8_t cir_zeros;      /* consecutive 0 bits received (EBLR stop) */
    bool dma_tx, dma_rx;    /* TX and RX DMA requests (before mode map) */
    uint8_t dma_tx_cnt, dma_rx_cnt; /* bytes moved since the request rose */
    uint8_t dma_level;      /* UART_nDMA_REQ[i] driven high: bit i */
    bool tx_wake;           /* WER[7]'s TX event, as last seen (edges) */
    bool rts_level;         /* RTS* pin, 1 = high (inactive) */
    bool dtr_level;         /* DTR* pin, 1 = high (from MCR, not migrated) */
    bool dsr_active;        /* unused since ti-ext v2 (modem_in) */
    bool brk_pending;       /* FIFO off: the RBR character is a break */
    uint8_t rx_err[64];     /* LSR[4:2] of each RX FIFO character, by slot */
    bool in_soft_reset;     /* SYSC.SOFTRESET under way */
    uint32_t fclk16;        /* the "baudbase" property: FCLK / 16 */
    /*
     * "fw-console": at a device reset, leave the UART as TI's boot
     * firmware leaves the console (16x mode, 8N1, 115200 baud), for a
     * machine started with -kernel, which skips that firmware.
     */
    bool fw_console;

    /*
     * Register slots (offset >> regshift, 0..127) above the 16550 core
     * whose read or write has already been logged as LOG_UNIMP; each slot
     * is logged once per direction so that a boot stays readable.
     */
    uint64_t unimp_read_logged[2];
    uint64_t unimp_write_logged[2];
};

/*
 * The module reset (a PSC LPSC's mod_g_rst_n): every register, the 16550
 * core's too, back to its reset value, as SYSC.SOFTRESET does.
 */
void am64_uart_module_reset(AM64Uart *au);

#endif
