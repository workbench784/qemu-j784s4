/*
 * QEMU 16550A UART emulation
 *
 * Copyright (c) 2003-2004 Fabrice Bellard
 * Copyright (c) 2008 Citrix Systems, Inc.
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

#ifndef HW_SERIAL_H
#define HW_SERIAL_H

#include "hw/core/qdev.h"
#include "chardev/char-fe.h"
#include "system/memory.h"
#include "qemu/fifo8.h"
#include "qom/object.h"

#define UART_FIFO_LENGTH    16      /* 16550A Fifo Length */

/*
 * Hooks for a device that wraps this 16550 core with more of the chip
 * (TI's UART: flow control, trigger levels). All are optional; with no
 * hooks set the core behaves as it always did.
 */
typedef struct SerialHooks {
    /* How many bytes the receiver takes now; @can is the core's answer */
    int (*can_receive)(void *opaque, int can);
    /*
     * A received byte, which the hook may change (bit order, word length);
     * false if it is consumed (a flow control character)
     */
    bool (*rx_char)(void *opaque, uint8_t *ch);
    /* After received bytes went into the RX FIFO or RBR */
    void (*rx_changed)(void *opaque);
    /* A break on the line: false if the receiver does not take it */
    bool (*rx_break)(void *opaque);
    /* True while the transmitter must not start the next byte */
    bool (*tx_stopped)(void *opaque);
    /* After a byte left the TX FIFO for the shift register */
    void (*tx_popped)(void *opaque);
    /*
     * The time one character takes on the line, in ns, and in @guard_ns
     * the idle time after it; 0 for a transmitter that sends at once, as
     * the core does without this hook
     */
    uint64_t (*tx_time)(void *opaque, uint64_t *guard_ns);
    /* After the transmitter went idle (LSR TEMT set) */
    void (*tx_done)(void *opaque);
    /* True while the RX data interrupt is masked (the timeout is not) */
    bool (*rhr_it_masked)(void *opaque);
    /* IIR of an interrupt below the modem status one, or 0x01 for none */
    uint8_t (*low_iir)(void *opaque);
    /* At the end of the core's reset, to put the wrapper's values back */
    void (*reset)(void *opaque);
} SerialHooks;

struct SerialState {
    DeviceState parent;

    uint16_t divider;
    uint8_t rbr; /* receive register */
    uint8_t thr; /* transmit holding register */
    uint8_t tsr; /* transmit shift register */
    uint8_t ier;
    uint8_t iir; /* read only */
    uint8_t lcr;
    uint8_t mcr;
    uint8_t lsr; /* read only */
    uint8_t msr; /* read only */
    uint8_t scr;
    uint8_t fcr;
    uint8_t fcr_vmstate; /* we can't write directly this value
                            it has side effects */
    /* NOTE: this hidden state is necessary for tx irq generation as
       it can be reset while reading iir */
    int thr_ipending;
    qemu_irq irq;
    CharFrontend chr;
    int last_break_enable;
    uint32_t baudbase;
    uint32_t fifo_size; /* FIFO depth, UART_FIFO_LENGTH unless set */
    uint32_t tsr_retry;
    guint watch_tag;
    bool wakeup;

    /* Time when the last byte was successfully sent out of the tsr */
    uint64_t last_xmit_ts;
    Fifo8 recv_fifo;
    Fifo8 xmit_fifo;
    /* Interrupt trigger level for recv_fifo */
    uint8_t recv_fifo_itl;

    QEMUTimer *fifo_timeout_timer;
    int timeout_ipending;           /* timeout interrupt pending state */

    uint64_t char_transmit_time;    /* time to transmit a char in ticks */
    uint64_t rx_timeout_ns;         /* RX FIFO timeout set by a wrapper, or 0 */
    /* Set by a wrapper; all 0 for the plain 16550 */
    QEMUTimer *tx_timer;            /* a paced character (hook tx_time) */
    uint8_t tx_phase;               /* SERIAL_TX_* in serial.c */
    int64_t tx_due;                 /* when the paced phase under way ends (virtual ns) */
    bool thr_irq_temt;              /* THR interrupt only once TEMT is set */
    bool rbr_keep;                  /* FIFO off: an overrun keeps RBR */
    int poll_msl;

    QEMUTimer *modem_status_poll;
    MemoryRegion io;

    const SerialHooks *hooks;       /* set by a wrapping device, or NULL */
    void *hooks_opaque;
};

extern const VMStateDescription vmstate_serial;
extern const MemoryRegionOps serial_io_ops;

#define TYPE_SERIAL "serial"
OBJECT_DECLARE_SIMPLE_TYPE(SerialState, SERIAL)

/* Recompute IIR and the interrupt line */
void serial_update_irq(SerialState *s);
/* Start the transmitter again after SerialHooks.tx_stopped turned false */
void serial_tx_kick(SerialState *s);
/* Recompute the line speed and character time from LCR, divisor, baudbase */
void serial_update_parameters(SerialState *s);

#endif
