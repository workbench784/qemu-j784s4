/*
 * QTest: TI J784S4 UARTs by behaviour.
 *
 * Part 1, the strict run: the independent cases of indep/uart-indep-test.c
 * (written from TI's documents only: TRM SPRUJ52E 12.1.6 and 5.5.33, the
 * register workbook sheet 244 (243_UART0), the interrupt appendix) are
 * compiled in here unchanged, with one difference: where that file reports
 * a disagreement with TI's documents as g_test_incomplete (which leaves the
 * suite green), this run fails the case.  So a pass here shows the
 * behaviour, and a model change that breaks one fails the suite.  Their
 * expectations are not touched here; the cases run under the path
 * /j784s4-uart-behav/indep/<name> (indep: /uart-indep/<name>).
 *
 * Part 2: cases of this file for behaviours the independent list leaves
 * out or calls untestable through a black box (model-side
 * views such as the DMA request lines), expectations from TI's documents.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>

static void strict_incomplete(const char *msg);
static void strict_add(const char *path, void (*fn)(void));
static int strict_run(void);

#define g_test_incomplete(m) strict_incomplete(m)
#define qtest_add_func(p, f) strict_add((p), (f))
#define g_test_run() strict_run()
#include "indep/uart-indep-test.c"
#undef g_test_run
#undef qtest_add_func
#undef g_test_incomplete

/* ---- part 1: the strict run of the independent cases ---- */

static void strict_incomplete(const char *msg)
{
    g_test_message("strict: %s", msg);
    g_test_fail();
}

static void strict_add(const char *path, void (*fn)(void))
{
    const char *name = g_str_has_prefix(path, "uart-indep/") ?
                       path + strlen("uart-indep/") : path;
    g_autofree char *p = g_strdup_printf("j784s4-uart-behav/indep/%s", name);

    (qtest_add_func)(p, fn);
}

/* ---- part 2: cases of this file ---- */

/* The QOM path of an instance of uarts[] (hw/arm/ti-j784s4.c) */
static char *uart_path(const Uart *u)
{
    int i = u - uarts;

    if (i < 10) {
        return g_strdup_printf("/machine/soc/main-uart[%d]", i);
    }
    return g_strdup(i == 10 ? "/machine/soc/mcu-uart0" :
                    "/machine/soc/wkup-uart0");
}

/* Step the virtual clock (ns) and read LSR[6] TX_SR_E */
static uint32_t temt_after(T *t, int64_t ns)
{
    qtest_clock_step(t->qts, ns);
    return rd(t, LSR) & 0x40;
}

/*
 * The frame on the line (TRM 12.1.6.3.8.1.3.1,
 * Table 12-87; sheet 244 UART_LCR): start bit, CHAR_LENGTH 5-8 data bits,
 * a parity bit with PARITY_EN, then 1 stop bit, or with NB_STOP 1.5 stop
 * bits for a 5-bit word and 2 for 6-8 bits. Seen as the time until LSR[6]
 * TX_SR_E ("transmitter hold and shift registers empty", sheet 244 LSR)
 * after one THR write: at 115200 baud (48 MHz / (16 x 26)) a bit is
 * 8.667 us. In loopback (MCR[4]) the character also comes back with only
 * its CHAR_LENGTH low bits.
 */
static void test_frame_time(void)
{
    static const struct {
        uint8_t lcr;
        int64_t bits2;          /* frame length in half bits */
    } f[] = {
        { 0x03, 20 },           /* 8N1: 1 + 8 + 1 */
        { 0x07, 22 },           /* 8N2 */
        { 0x0b, 22 },           /* 8O1 */
        { 0x1f, 24 },           /* 8E2 */
        { 0x3b, 22 },           /* 8, parity forced 0, 1 stop */
        { 0x00, 14 },           /* 5N1 */
        { 0x04, 15 },           /* 5N1.5 */
        { 0x0c, 17 },           /* 5O1.5 */
        { 0x05, 18 },           /* 6N2 */
        { 0x06, 20 },           /* 7N2 */
    };
    const int64_t bit_ns = 8667;    /* 26 / 3 MHz, rounded up */
    T *t = t_start(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    for (size_t i = 0; i < ARRAY_SIZE(f); i++) {
        int64_t frame = f[i].bits2 * bit_ns / 2;
        uint8_t want = 0xff >> (3 - (f[i].lcr & 3));

        g_test_message("LCR %02x: frame %" PRId64 " ns", f[i].lcr, frame);
        wr(t, LCR, f[i].lcr);
        g_assert_cmphex(rd(t, LSR) & 0x40, ==, 0x40);
        wr(t, THR, 0xff);
        g_assert_cmphex(temt_after(t, frame - 2000), ==, 0);
        g_assert_cmphex(temt_after(t, 4000), ==, 0x40);
        g_assert_cmpuint(rd(t, RXLVL), ==, 1);
        g_assert_cmphex(rd(t, RHR) & want, ==, want);
    }
    t_end(t);
}

/*
 * FCR[5:4] TX_FIFO_TRIG (written with EFR[4] = 1) gives 8, 16,
 * 32 or 56 spaces (Table 12-75, SCR[6] = 0, TLR[3:0] = 0); the THR
 * interrupt is up while the TX FIFO has at least that many spaces
 * (Table 12-72).
 */
static void test_tx_trigger_fcr_levels(void)
{
    static const unsigned spaces[4] = { 8, 16, 32, 56 };
    T *t = t_start(U0);

    setup_uart(t, DIV_115200, 0);
    enhanced(t, true);
    tx_hold(t, true);
    wr(t, IER, 0x02);
    for (unsigned n = 0; n < 4; n++) {
        wr(t, FCR, 0x07 | (n << 4));
        g_assert_cmpuint(rd(t, TXLVL), ==, 0);
        for (unsigned i = 0; i < 64 - spaces[n]; i++) {
            wr(t, THR, i);
        }
        g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_THR);
        wr(t, THR, 0x55);
        g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    }
    t_end(t);
}

/*
 * with MDR1 MODE_SELECT = 7 (disable, the reset state) the UART
 * mode interrupts are still raised unless IER disables them, and IIR
 * shows them (sheet 244 UART_MDR1 note): the THR interrupt and, in
 * loopback, the modem status interrupt (Table 12-72).
 */
static void test_disabled_mode_irqs(void)
{
    T *t = t_start_irq(U0);

    g_assert_cmphex(rd(t, MDR1), ==, 0x07);
    g_assert_false(irq(t));
    wr(t, IER, 0x02);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_THR);
    g_assert_true(irq(t));
    wr(t, IER, 0x00);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    wr(t, MCR, 0x10);
    (void)rd(t, MSR);
    wr(t, MCR, 0x12);           /* loopback: RTS into CTS, MSR[0] */
    wr(t, IER, 0x08);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_MSI);
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, MSR) & 0x01, ==, 0x01);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    t_end(t);
}

/*
 * The RTS* output (TRM Table 12-68 note
 * 4: active low; MCR[1] = 1 activates it; inactive after a module reset,
 * in loopback, or with MCR[1] = 0; with auto-RTS (EFR[6]) the receiver
 * threshold logic drives it: deasserted when the RX FIFO reaches TCR[3:0]
 * x 4 HALT, reasserted when it comes down to TCR[7:4] x 4 START,
 * 12.1.6.3.8.1.3.2, 12.1.6.3.6.1.2). The pin is the instance's "rts-n"
 * GPIO out (true = high = inactive).
 */
static void test_rts_pin(void)
{
    T *t = t_start_ser(false);
    g_autofree char *path = NULL;
    uint8_t buf[8];

    g_assert(t);
    path = uart_path(t->u);
    qtest_irq_intercept_out_named(t->qts, path, "rts-n");
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x02);
    wr(t, MCR, 0x00);
    g_assert_true(qtest_get_irq(t->qts, 0));    /* MCR[1] = 0: inactive */
    wr(t, MCR, 0x02);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* MCR[1] = 1: active */
    wr(t, MCR, 0x12);
    g_assert_true(qtest_get_irq(t->qts, 0));    /* loopback: inactive */
    wr(t, MCR, 0x02);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, SYSC, 0x02);                          /* module reset */
    g_assert_true(qtest_get_irq(t->qts, 0));
    g_assert_cmphex(rd(t, MCR), ==, 0x00);

    /* auto-RTS, HALT 8, START 4 */
    setup_uart(t, DIV_115200, 0);
    mode_b(t);
    wr(t, EFR, 0x50);                           /* AUTO_RTS_EN, ENHANCED_EN */
    mode_op(t);
    wr(t, MCR, 0x40);                           /* TCR_TLR submode */
    wr(t, TCR, 0x12);
    wr(t, MCR, 0x02);
    wr(t, FCR, 0x07);
    g_assert_false(qtest_get_irq(t->qts, 0));
    memset(buf, 'h', sizeof(buf));
    ser_send(t, buf, 7);
    g_assert_cmpuint(wait_rxlvl(t, 7), ==, 7);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* 7 < HALT */
    ser_send1(t, 'h');
    g_assert_cmpuint(wait_rxlvl(t, 8), ==, 8);
    qtest_clock_step(t->qts, 100000);           /* the delay (rts-halt-delay) */
    g_assert_true(qtest_get_irq(t->qts, 0));    /* HALT reached */
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'h');
    }
    g_assert_true(qtest_get_irq(t->qts, 0));    /* 5 > START */
    g_assert_cmphex(rd(t, RHR), ==, 'h');
    g_assert_false(qtest_get_irq(t->qts, 0));   /* START: reasserted */
    t_end(t);
}

/*
 * with auto-RTS the RTS* output goes inactive a delay after the
 * RX FIFO reaches HALT (TRM 12.1.6.3.6.1.2): [4 + 16 x (1 + CHAR_LENGTH +
 * parity + stop - 0.5)] baud clocks + 4 FCLK, the baud clock being
 * DLH:DLL FCLK periods (16 to a bit in 16x mode; 48 MHz FCLK). At divisor
 * 26 (bit 8.67 us, baud clock 0.54 us): 8N1 is 156 baud clocks + 4 FCLK,
 * 84.7 us; 7E2 (1 + 7 + 1 + 2 bits) 172, 93.4 us. RTS* stays active
 * while the delay runs, and comes not at all if the level is read back
 * down to START within it.
 */
static void rts_halt_case(T *t, uint8_t lcr, int64_t before, int64_t after)
{
    uint8_t buf[8];

    setup_uart(t, DIV_115200, 0);
    mode_b(t);
    wr(t, EFR, 0x50);                           /* AUTO_RTS_EN, ENHANCED_EN */
    mode_op(t);
    wr(t, MCR, 0x40);                           /* TCR_TLR submode */
    wr(t, TCR, 0x12);                           /* HALT 8, START 4 */
    wr(t, MCR, 0x02);
    wr(t, LCR, lcr);
    wr(t, FCR, 0x07);
    g_assert_false(qtest_get_irq(t->qts, 0));
    memset(buf, 'd', sizeof(buf));
    ser_send(t, buf, 8);
    g_assert_cmpuint(wait_rxlvl(t, 8), ==, 8);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* HALT: delay running */
    qtest_clock_step(t->qts, before);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* still active */
    qtest_clock_step(t->qts, after - before);
    g_assert_true(qtest_get_irq(t->qts, 0));    /* deasserted */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'd');
    }
    g_assert_false(qtest_get_irq(t->qts, 0));   /* START: reasserted */

    /* HALT again, read down to START before the delay ends */
    ser_send(t, buf, 4);
    g_assert_cmpuint(wait_rxlvl(t, 8), ==, 8);
    g_assert_false(qtest_get_irq(t->qts, 0));
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'd');
    }
    qtest_clock_step(t->qts, 2 * after);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* never deasserted */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'd');
    }
}

static void test_rts_halt_delay(void)
{
    T *t = t_start_ser(false);
    g_autofree char *path = NULL;

    g_assert(t);
    path = uart_path(t->u);
    qtest_irq_intercept_out_named(t->qts, path, "rts-n");
    rts_halt_case(t, 0x03, 84000, 85500);       /* 8N1: 84.7 us */
    rts_halt_case(t, 0x1e, 92500, 94500);       /* 7E2: 93.4 us */
    t_end(t);
}

/*
 * The DTR* output (TRM Table 12-68 note 7, sheet 244
 * UART_MCR[0]: MCR[0] = 1 activates it (low), 0 forces it inactive
 * (high), so a module reset (MCR reset 0h) leaves it inactive). In
 * loopback it is inactive as RTS* is (the model's choice, HW-VERIFY in
 * hw/char/ti-am64-uart.c). The pin is the instance's "dtr-n" GPIO out.
 */
static void test_dtr_pin(void)
{
    T *t = t_start(U0);
    g_autofree char *path = uart_path(U0);

    qtest_irq_intercept_out_named(t->qts, path, "dtr-n");
    setup_uart(t, DIV_115200, 0);
    wr(t, MCR, 0x01);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, MCR, 0x00);
    g_assert_true(qtest_get_irq(t->qts, 0));
    wr(t, MCR, 0x01);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, MCR, 0x11);
    g_assert_true(qtest_get_irq(t->qts, 0));
    wr(t, MCR, 0x01);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, SYSC, 0x02);
    g_assert_true(qtest_get_irq(t->qts, 0));
    t_end(t);
}

/*
 * RS-485 direction (TRM 12.1.6.3.8.2.1, sheet 244
 * UART_MDR3[4:3]): with DIR_EN the DIR (RTS*) pin is set to transmit while
 * the TX FIFO or shift register holds data, and to receive only after a
 * guard band of 3 bit clocks once the shift register is empty; DIR_POL 0:
 * low while transmitting, high while receiving. At 115200 baud an 8N1
 * character is 86.67 us and the guard 26 us.
 */
static void test_rs485_guard(void)
{
    T *t = t_start_ser(false);
    g_autofree char *path = NULL;
    uint8_t c;

    g_assert(t);
    path = uart_path(t->u);
    qtest_irq_intercept_out_named(t->qts, path, "rts-n");
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x02);
    wr(t, MCR, 0x00);
    wr(t, MDR3, 0x10);                          /* DIR_EN, DIR_POL 0 */
    g_assert_true(qtest_get_irq(t->qts, 0));    /* idle: receive */
    wr(t, THR, 'r');
    g_assert_false(qtest_get_irq(t->qts, 0));   /* transmit */
    g_assert_cmphex(temt_after(t, 84000), ==, 0);
    g_assert_false(qtest_get_irq(t->qts, 0));
    g_assert_cmphex(temt_after(t, 4000), ==, 0x40);     /* 88 us */
    g_assert_false(qtest_get_irq(t->qts, 0));   /* in the guard band */
    g_assert_cmphex(temt_after(t, 22000), ==, 0x40);    /* 110 us */
    g_assert_false(qtest_get_irq(t->qts, 0));
    g_assert_cmphex(temt_after(t, 5000), ==, 0x40);     /* 115 us */
    g_assert_true(qtest_get_irq(t->qts, 0));    /* receive */
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'r');
    /* a new character inside the guard band keeps the transmit side */
    wr(t, THR, 's');
    temt_after(t, 90000);
    wr(t, THR, 't');
    g_assert_false(qtest_get_irq(t->qts, 0));
    temt_after(t, 90000);
    g_assert_false(qtest_get_irq(t->qts, 0));
    temt_after(t, 30000);
    g_assert_true(qtest_get_irq(t->qts, 0));
    t_end(t);
}

/*
 * software flow control on transmit, EFR[3:2] = 10
 * (XON1/XOFF1, Table 12-88): two XOFF1 go out when the RX FIFO reaches
 * TCR HALT (12.1.6.3.8.1.3.3.2); turned off after an XOFF was sent, the
 * module sends XON by itself (the note there). XON/XOFF go out like data:
 * with a 7-bit word only their 7 low bits.
 */
static void test_swflow_tx_off_and_word(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[8];
    size_t n;

    g_assert(t);
    setup_uart(t, DIV_115200, 0);
    mode_b(t);
    wr(t, EFR, 0x18);                           /* ENHANCED_EN, TX XON1/XOFF1 */
    wr(t, XON1, 0x11);
    wr(t, XOFF1, 0x93);
    wr(t, LCR, 0x02);                           /* 7N1, operational */
    wr(t, MCR, 0x40);
    wr(t, TCR, 0x12);                           /* HALT 8, START 4 */
    wr(t, MCR, 0x00);
    wr(t, FCR, 0x07);
    memset(buf, 'f', sizeof(buf));
    ser_send(t, buf, 8);
    g_assert_cmpuint(wait_rxlvl(t, 8), ==, 8);
    g_assert_cmpuint(ser_recv(t, buf, 2), ==, 2);
    g_assert_cmphex(buf[0], ==, 0x13);
    g_assert_cmphex(buf[1], ==, 0x13);
    mode_b(t);
    wr(t, EFR, 0x10);                           /* software flow control off */
    wr(t, LCR, 0x02);
    n = ser_recv_step(t, buf, sizeof(buf), 50, 1000000);
    g_assert_cmpuint(n, >=, 1);
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(buf[i], ==, 0x11);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 8);
    t_end(t);
}

static bool dreq(T *t, int n)
{
    (void)rd(t, SPR);
    return qtest_get_irq(t->qts, n);
}

/*
 * The DMA requests USARTi_DMA0 (TX in
 * mode 1) and USARTi_DMA1 (RX), the instance's "dma-req" 0 and 1 (TRM
 * 12.1.6.3.6.4, Table 12-67):
 * - the TX DMA disable sequence of 12.1.6.3.6.4.1 (mode 1 by FCR[3]):
 *   SCR[2:1] = 01, SCR[0] = 1 (mode 1 kept, FCR[3] then ignored),
 *   FCR[3] = 0, FCR[2:1] = 11, SCR[2:1] = 10 (mode 2, RX only: no TX
 *   request), FCR[2:1] = 11, SCR[2:1] = 00 (no DMA, no request);
 * - SSR[2] DMA_COUNTER_RST (sheet 244): 1 resets the DMA counter with a
 *   FIFO clear, 0 keeps it; a TX request is deasserted once the trigger's
 *   number of bytes is written (12.1.6.3.6.4.2);
 * - the TX threshold: MDR3[2] with TX_DMA_THRESHOLD, the default (64 -
 *   TX trigger spaces) when threshold + trigger exceeds 64 (12.1.6.3.6.4);
 * - triggers from TLR (TX TLR[3:0] x 4 spaces, RX TLR[7:4] x 4, Tables
 *   12-75, 12-76): RX request at the trigger, deasserted after that many
 *   reads; TX deasserted after that many writes, asserted while the FIFO
 *   is below 64 - spaces.
 */
static void test_dma_sequences(void)
{
    T *t = t_start(U0);
    g_autofree char *path = uart_path(U0);
    int i;

    qtest_irq_intercept_out_named(t->qts, path, "dma-req");
    setup_uart(t, DIV_115200, 0);
    tx_hold(t, true);

    /* the disable sequence, 1.a-g */
    wr(t, FCR, 0x09);                           /* FIFO, DMA mode 1 */
    g_assert_true(dreq(t, 0));
    g_assert_false(dreq(t, 1));
    wr(t, SCR, 0x02);                           /* a */
    g_assert_true(dreq(t, 0));
    wr(t, SCR, 0x03);                           /* b */
    g_assert_true(dreq(t, 0));
    wr(t, FCR, 0x01);                           /* c: FCR[3] ignored */
    g_assert_true(dreq(t, 0));
    wr(t, FCR, 0x07);                           /* d */
    g_assert_true(dreq(t, 0));
    wr(t, SCR, 0x05);                           /* e: mode 2, RX only */
    g_assert_false(dreq(t, 0));
    g_assert_false(dreq(t, 1));
    wr(t, FCR, 0x07);                           /* f */
    g_assert_false(dreq(t, 0));
    g_assert_false(dreq(t, 1));
    wr(t, SCR, 0x01);                           /* g: no DMA */
    g_assert_false(dreq(t, 0));
    g_assert_false(dreq(t, 1));
    for (i = 0; i < 8; i++) {
        wr(t, THR, i);
    }
    g_assert_false(dreq(t, 0));
    g_assert_false(dreq(t, 1));

    /* SSR[2], with TX_DMA_THRESHOLD 6 (6 + 8 <= 64) and trigger 8 */
    wr(t, SCR, 0x00);
    wr(t, MDR3, 0x04);
    wr(t, TXDMATH, 6);
    for (int rst = 0; rst < 2; rst++) {
        wr(t, SSR, rst ? 0x04 : 0x00);
        wr(t, FCR, 0x0f);                       /* mode 1, FIFOs cleared */
        wr(t, SSR, 0x04);
        wr(t, FCR, 0x0f);                       /* counter 0 either way */
        wr(t, SSR, rst ? 0x04 : 0x00);
        g_assert_true(dreq(t, 0));
        for (i = 0; i < 4; i++) {
            wr(t, THR, i);
        }
        wr(t, FCR, 0x0d);                       /* TX FIFO clear */
        g_assert_cmpuint(rd(t, TXLVL), ==, 0);
        for (i = 0; i < 8; i++) {
            wr(t, THR, i);
        }
        g_assert_cmpuint(rd(t, TXLVL), ==, 8);
        /*
         * SSR[2] = 1: 8 bytes since the clear, deasserted at level 8 >= 6.
         * SSR[2] = 0: 8 bytes counted at the 4th write, asserted again
         * (level 4 < 6), 4 since.
         */
        g_assert_cmpint(dreq(t, 0), ==, !rst);
    }
    wr(t, SSR, 0x04);

    /* threshold 60 + trigger 8 > 64: the default threshold 56 */
    wr(t, TXDMATH, 60);
    wr(t, FCR, 0x0f);
    for (i = 0; i < 56; i++) {
        wr(t, THR, i);
    }
    g_assert_false(dreq(t, 0));
    wr(t, MDR3, 0x00);

    /* TLR triggers: TX 4 spaces (threshold 60), RX 12 characters */
    tcr_tlr(t, true);
    wr(t, TLR, 0x31);
    tcr_tlr(t, false);
    wr(t, FCR, 0x0f);
    g_assert_true(dreq(t, 0));
    for (i = 0; i < 56; i++) {
        wr(t, THR, i);
    }
    g_assert_true(dreq(t, 0));                  /* 56 < 60 */
    for (i = 0; i < 4; i++) {
        wr(t, THR, i);
    }
    g_assert_false(dreq(t, 0));                 /* 60: not below 60 */
    wr(t, FCR, 0x0f);
    tx_hold(t, false);
    wr(t, MCR, 0x10);                           /* loopback */
    for (i = 0; i < 11; i++) {
        wr(t, THR, 'a' + i);
    }
    for (i = 0; i < 400 && rd(t, RXLVL) < 11; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 11);
    g_assert_false(dreq(t, 1));
    wr(t, THR, 'l');
    for (i = 0; i < 400 && rd(t, RXLVL) < 12; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 12);
    g_assert_true(dreq(t, 1));
    for (i = 0; i < 11; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'a' + i);
        g_assert_true(dreq(t, 1));
    }
    g_assert_cmphex(rd(t, RHR), ==, 'l');
    g_assert_false(dreq(t, 1));
    t_end(t);
}

/*
 * autobaud (MDR1 MODE_SELECT = 2, TRM 12.1.6.3.8.1.3.4): a valid
 * AT, the data after it and <CR> go to the RX FIFO, other characters do
 * not; the first detection raises an interrupt (the RHR one, which TI
 * recommends to enable) and sets UASR; no echo in hardware; DLL, DLH and
 * LCR[5:0] are not used: received and sent characters take UASR's
 * settings (the model detects 115.2 kbaud, 8 bits, no parity) whatever
 * the divisor and the LCR word length say.
 */
static void test_autobaud_lcr_unused(void)
{
    T *t = t_start_ser(true);
    uint8_t c = 0;
    int i;

    g_assert(t);
    setup_uart(t, 1, 2);                        /* divisor 1, autobaud */
    wr(t, LCR, 0x00);                           /* LCR: 5 bits, no parity */
    wr(t, FCR, 0x01);
    wr(t, IER, 0x01);
    g_assert_false(irq(t));
    ser_send(t, "xyAT", 4);
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    for (i = 0; i < 100 && !irq(t); i++) {
        qtest_clock_step(t->qts, 100000);       /* RX time-out: 4 chars */
    }
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_TO);
    wr(t, LCR, 0x80);
    g_assert_cmphex(rd(t, UASR), ==, 0x21);     /* 8 bits, 115.2 kbaud */
    wr(t, LCR, 0x00);
    g_assert_cmphex(rd(t, RHR), ==, 'A');       /* 41h, not its 5 low bits */
    g_assert_cmphex(rd(t, RHR), ==, 'T');
    g_assert_false(irq(t));
    ser_send(t, "\xc5\r", 2);
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    g_assert_cmphex(rd(t, RHR), ==, 0xc5);
    g_assert_cmphex(rd(t, RHR), ==, '\r');
    /* no echo in hardware (12.1.6.3.8.1.3.4): nothing came back */
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 5, 1000000), ==, 0);
    /* transmit: 8 bits at 115.2 kbaud (10 x 8.667 us), not 5 at divisor 1 */
    wr(t, THR, 0xc5);
    g_assert_cmphex(temt_after(t, 80000), ==, 0);
    g_assert_cmphex(temt_after(t, 10000), ==, 0x40);
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 0xc5);
    t_end(t);
}

/*
 * LCR[6] BREAK_EN pulls TX low while it is 1
 * (TRM 12.1.6.3.8.1.3.7.2); in MCR[4] loopback TX is looped back to RX
 * (sheet 244 UART_MCR[4]), where the break shows as LSR[4] BI with a zero
 * character, LSR[7] RX_FIFO_STS and the line status interrupt (Table
 * 12-72), cleared by the RHR read. Outside loopback the receiver sees
 * nothing; in IrDA/CIR mode there is no break;
 * in autobaud a break while the AT is being acquired is not recognized
 * (12.1.6.3.8.1.3.4), one after a valid AT is.
 */
static void test_loopback_break(void)
{
    T *t = t_start_irq(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, IER, 0x04);
    wr(t, LCR, 0x43);                           /* not in loopback */
    wr(t, LCR, 0x03);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    g_assert_false(irq(t));
    wr(t, MCR, 0x10);
    wr(t, LCR, 0x43);                           /* break in loopback */
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_LSI);
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x91);
    g_assert_cmpuint(rd(t, RXLVL), ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 0x00);
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x00);
    g_assert_false(irq(t));
    wr(t, LCR, 0x03);                           /* break off: no more */
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    wr(t, THR, 'b');                            /* the line works again */
    for (i = 0; i < 400 && rd(t, RXLVL) < 1; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmphex(rd(t, LSR) & 0x11, ==, 0x01);
    g_assert_cmphex(rd(t, RHR), ==, 'b');
    /* IrDA SIR (MDR1 = 1): no break on the receiver */
    wr(t, MDR1, 1);
    wr(t, LCR, 0x43);
    wr(t, LCR, 0x03);
    wr(t, MDR1, 0);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    /* autobaud (MDR1 = 2): no break before the AT, a break after it */
    wr(t, MDR1, 2);
    wr(t, LCR, 0x43);
    wr(t, LCR, 0x03);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    g_assert_cmphex(rd(t, LSR) & 0x10, ==, 0);
    wr(t, THR, 'A');
    wr(t, THR, 'T');
    for (i = 0; i < 400 && rd(t, RXLVL) < 2; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    wr(t, LCR, 0x43);
    g_assert_cmpuint(rd(t, RXLVL), ==, 3);
    g_assert_cmphex(rd(t, RHR), ==, 'A');
    g_assert_cmphex(rd(t, RHR), ==, 'T');
    g_assert_cmphex(rd(t, LSR) & 0x11, ==, 0x11);
    g_assert_cmphex(rd(t, RHR), ==, 0x00);
    wr(t, LCR, 0x03);
    t_end(t);
}

/*
 * A break from the line (telnet IAC BREAK on the
 * serial_hd(0) instance) is not taken while the receiver is disabled
 * (MDR1 = 7, the reset state, Table 12-82); with MDR1 = 0 it is: LSR[4]
 * BI with a zero character (Table 12-72).
 */
static void test_break_receiver_off(void)
{
    const Uart *u = ser_uart();
    static const uint8_t brk[2] = { 0xff, 0xf3 };  /* telnet IAC BREAK */
    T *t;
    int i;

    g_assert(u);
    t = t_start_full(u, true, false, true);
    mode_a(t);
    wr(t, DLL, DIV_115200);
    mode_op(t);
    wr(t, FCR, 0x07);
    for (i = 0; i < 50; i++) {
        (void)rd(t, SPR);       /* main loop turns: accept, telnet init */
        g_usleep(2000);
    }
    ser_drain(t);
    g_assert_cmphex(rd(t, MDR1), ==, 0x07);
    ser_send(t, brk, 2);
    for (i = 0; i < 200; i++) {
        (void)rd(t, SPR);
        g_usleep(1000);
    }
    g_assert_cmphex(rd(t, LSR) & 0x11, ==, 0);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    wr(t, MDR1, 0);
    ser_send(t, brk, 2);
    for (i = 0; i < 1000 && !(rd(t, LSR) & 0x10); i++) {
        g_usleep(1000);
    }
    g_assert_cmphex(rd(t, LSR) & 0x11, ==, 0x11);
    g_assert_cmphex(rd(t, RHR), ==, 0x00);
    t_end(t);
}

/* Loopback: wait until the RX FIFO holds n characters */
static void rx_wait(T *t, uint32_t n)
{
    int i;

    for (i = 0; i < 2000 && rd(t, RXLVL) < n; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, n);
}

/* A break in loopback (LCR[6] on and off): one zero character with BI */
static void loop_brk(T *t)
{
    wr(t, LCR, 0x43);
    wr(t, LCR, 0x03);
}

/*
 * TRM 12.1.6.3.8.1.3.5 (G35 of TRM 12.1.6): LSR[4:2] are the
 * errors of the character at the top of the RX FIFO, the next RHR returns;
 * reading LSR does not move them, reading RHR does. LSR[7] RX_FIFO_STS is
 * set while any character in the RX FIFO has an error and drives the line
 * status interrupt (12.1.6.3.5.1.1, Table 12-72). Breaks in loopback
 * between ordinary characters: a b BRK c BRK d; then again with the FIFO
 * read pointer wrapped round; then with the FIFO off (BI of RBR).
 */
static void test_lsr_errors_per_char(void)
{
    static const struct {
        uint8_t ch, lsr;            /* RHR, then LSR & 0x91 after it */
    } seq[] = {
        { 'a', 0x81 }, { 'b', 0x91 }, { 0x00, 0x81 }, { 'c', 0x91 },
        { 0x00, 0x01 }, { 'd', 0x00 },
    };
    T *t = t_start_irq(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    wr(t, IER, 0x04);                           /* line status only */
    wr(t, THR, 'a');
    wr(t, THR, 'b');
    rx_wait(t, 2);
    g_assert_false(irq(t));
    loop_brk(t);
    wr(t, THR, 'c');
    rx_wait(t, 4);
    loop_brk(t);
    wr(t, THR, 'd');
    rx_wait(t, 6);
    /* 'a' at the top: no BI, but errors in the FIFO */
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_LSI);
    g_assert_cmphex(rd(t, LSR) & 0x9d, ==, 0x81);
    g_assert_cmphex(rd(t, LSR) & 0x9d, ==, 0x81);   /* the read moves nothing */
    for (i = 0; i < ARRAY_SIZE(seq); i++) {
        g_assert_cmphex(rd(t, RHR), ==, seq[i].ch);
        g_assert_cmphex(rd(t, LSR) & 0x91, ==, seq[i].lsr);
        g_assert_cmphex(rd(t, LSR) & 0x91, ==, seq[i].lsr);
        g_assert_cmpint(irq(t), ==, !!(seq[i].lsr & 0x80));
    }
    /* 58 characters, a break, 'y': from slot 6 round to slot 1 */
    for (i = 0; i < 58; i++) {
        wr(t, THR, 'A' + i % 26);
    }
    rx_wait(t, 58);
    loop_brk(t);
    wr(t, THR, 'y');
    rx_wait(t, 60);
    for (i = 0; i < 58; i++) {
        g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x81);
        g_assert_cmphex(rd(t, RHR), ==, 'A' + i % 26);
    }
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x91);
    g_assert_cmphex(rd(t, RHR), ==, 0x00);
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x01);
    g_assert_false(irq(t));
    g_assert_cmphex(rd(t, RHR), ==, 'y');
    /* FIFO off: BI of the character in RBR, until RHR reads it */
    wr(t, FCR, 0x00);
    loop_brk(t);
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x91);
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x91);
    g_assert_cmphex(rd(t, RHR), ==, 0x00);
    g_assert_cmphex(rd(t, LSR) & 0x91, ==, 0x00);
    g_assert_false(irq(t));
    t_end(t);
}

/*
 * MDR1 MODE_SELECT takes effect written in operational mode
 * (LCR[7] = 0, TRM 12.1.6.3.7.2; Table 12-82): 0 UART 16x, 3 UART 13x
 * (a character of 10 bits at divisor 26: 86.7 us, 70.4 us), 7 disabled
 * (nothing transmitted). Also MDR3[1] NONDEFAULT_FREQ with
 * FREQ_SEL, the samples per bit (sheet 244 UART_FREQ_SEL, set before
 * MDR3[1]), in place of the 16: FREQ_SEL 8 halves the 16x bit time.
 */
static void test_mode_select_op(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    g_assert_cmphex(rd(t, LCR), ==, 0x03);
    wr(t, THR, 0x31);                           /* 16x: 86.7 us */
    g_assert_cmphex(temt_after(t, 84000), ==, 0);
    g_assert_cmphex(temt_after(t, 4000), ==, 0x40);
    wr(t, MDR1, 3);                             /* 13x: 70.4 us */
    wr(t, THR, 0x32);
    g_assert_cmphex(temt_after(t, 68000), ==, 0);
    g_assert_cmphex(temt_after(t, 4000), ==, 0x40);
    wr(t, MDR1, 0);
    wr(t, FREQ_SEL, 8);
    wr(t, MDR3, 0x02);                          /* 8 samples: 43.3 us */
    wr(t, THR, 0x33);
    g_assert_cmphex(temt_after(t, 41000), ==, 0);
    g_assert_cmphex(temt_after(t, 4000), ==, 0x40);
    wr(t, MDR3, 0x00);
    g_assert_cmpuint(rd(t, RXLVL), ==, 3);
    for (i = 0; i < 3; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 0x31 + i);
    }
    wr(t, MDR1, 7);                             /* disabled */
    wr(t, THR, 0x34);
    for (i = 0; i < 10; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    t_end(t);
}

/*
 * FCR[3:0] (FIFO_EN, the FIFO clears, DMA_MODE) are changed
 * while the baud clock is stopped, DLL = DLH = 0 (sheet 244 UART_FCR),
 * the state after reset: FIFO_EN shows in IIR[7:6], FCR[2] empties the
 * TX FIFO, FCR[3] DMA mode 1 asserts the TX DMA request (the "dma-req" 0
 * line) for an empty TX FIFO; then the divisor starts the baud clock and
 * the FIFO works (12.1.6.4.4: FIFOs before the divisor).
 */
static void test_fcr_divisor_stopped(void)
{
    T *t = t_start(U0);
    g_autofree char *path = uart_path(U0);
    int i;

    qtest_irq_intercept_out_named(t->qts, path, "dma-req");
    mode_a(t);
    g_assert_cmphex(rd(t, DLL), ==, 0);
    g_assert_cmphex(rd(t, DLH), ==, 0);
    mode_op(t);
    wr(t, MDR1, 0);                             /* UART 16x, no baud clock */
    tx_hold(t, true);
    wr(t, FCR, 0x01);
    g_assert_cmphex(rd(t, IIR) & 0xc0, ==, 0xc0);
    for (i = 0; i < 3; i++) {
        wr(t, THR, i);
    }
    g_assert_cmpuint(rd(t, TXLVL), ==, 3);
    wr(t, FCR, 0x05);                           /* TX FIFO clear */
    g_assert_cmpuint(rd(t, TXLVL), ==, 0);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, FCR, 0x09);                           /* DMA mode 1 */
    (void)rd(t, SPR);
    g_assert_true(qtest_get_irq(t->qts, 0));
    wr(t, FCR, 0x01);
    (void)rd(t, SPR);
    g_assert_false(qtest_get_irq(t->qts, 0));
    tx_hold(t, false);
    setup_uart(t, DIV_115200, 0);               /* the baud clock runs */
    wr(t, MCR, 0x10);
    for (i = 0; i < 4; i++) {
        wr(t, THR, 'f' + i);
    }
    for (i = 0; i < 400 && rd(t, RXLVL) < 4; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    g_assert_cmpuint(rd(t, RXLVL), ==, 4);
    g_assert_cmphex(rd(t, LSR) & 0x02, ==, 0);
    t_end(t);
}

/*
 * XON-any (MCR[5], TRM 12.1.6.3.8.1.3.3): after an XOFF, any
 * character resumes transmission, and it is written into the RX FIFO
 * even if it is a software flow character (the note there): here XON1.
 * With special character detect (EFR[5]) the special character (XOFF2)
 * received after XOFF1 does not resume transmission and is stored.
 */
static void test_xon_any_flow_char(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    g_assert(t);
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x02, 0x11, 0x13, 0x21, 0x23);  /* RX XON1/XOFF1 */
    wr(t, MCR, 0x20);
    wr(t, IER, 0x20);
    ser_send1(t, 0x13);
    g_assert_cmphex(wait_iir(t, IIR_XOFF, 1000), ==, IIR_XOFF);
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);  /* XOFF1 not stored */
    wr(t, THR, 'Y');
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 20, 1000000), ==, 0);
    ser_send1(t, 0x11);                         /* XON1 as XON-any */
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'Y');
    g_assert_cmphex(wait_lsr(t, 1, 1, 1000) & 1, ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 0x11);
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);

    /* special character detect with RX XON1/XOFF1, XON-any on */
    set_xon_xoff(t, 0x22, 0x11, 0x13, 0x21, 0x7e);
    ser_send1(t, 0x13);
    g_assert_cmphex(wait_iir(t, IIR_XOFF, 1000), ==, IIR_XOFF);
    wr(t, THR, 'Z');
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 20, 1000000), ==, 0);
    ser_send1(t, 0x7e);                         /* the special character */
    g_assert_cmphex(wait_lsr(t, 1, 1, 1000) & 1, ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 0x7e);
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 20, 1000000), ==, 0);
    ser_send1(t, 'q');                          /* any other: resumes */
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'Z');
    g_assert_cmphex(wait_lsr(t, 1, 1, 1000) & 1, ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 'q');
    t_end(t);
}

/*
 * 12.1.6.3.8.1.3.3 Table 12-88, the XON2/XOFF2 options: EFR[1:0] = 1, the
 * receiver compares XON2/XOFF2: XOFF2 halts the transmitter, XON2 resumes
 * it, neither is stored, XOFF1 is then ordinary data; EFR[3:2] = 1, the
 * transmitter sends XOFF2 when the RX FIFO reaches TCR HALT and XON2 when
 * it comes down to TCR START (12.1.6.3.8.1.3.3.2; how many of each TI
 * does not say: HW-VERIFY in the model).
 */
static void test_flow_xon2_xoff2(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[8], c = 0;
    size_t n;

    g_assert(t);
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x01, 0x11, 0x13, 0x21, 0x23);  /* RX XON2/XOFF2 */
    ser_send1(t, 0x23);
    for (int i = 0; i < 50; i++) {
        (void)rd(t, SPR);
        g_usleep(1000);
    }
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);  /* XOFF2 not stored */
    wr(t, THR, 'a');
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 20, 1000000), ==, 0);
    ser_send1(t, 0x21);                         /* XON2 */
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'a');
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);  /* XON2 not stored */
    ser_send1(t, 0x13);                         /* XOFF1: data here */
    g_assert_cmphex(wait_lsr(t, 1, 1, 1000) & 1, ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 0x13);

    /* transmit XON2/XOFF2: HALT 8, START 4 */
    tcr_tlr(t, true);
    wr(t, TCR, 0x12);
    tcr_tlr(t, false);
    set_xon_xoff(t, 0x04, 0x11, 0x13, 0x21, 0x23);
    memset(buf, 'x', sizeof(buf));
    ser_send(t, buf, 8);
    g_assert_cmpuint(wait_rxlvl(t, 8), ==, 8);
    n = ser_recv(t, buf, 2);
    g_assert_cmpuint(n, >=, 1);
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(buf[i], ==, 0x23);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 'x');
    }
    n = ser_recv(t, buf, 2);
    g_assert_cmpuint(n, >=, 1);
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(buf[i], ==, 0x21);
    }
    t_end(t);
}

/*
 * 12.1.6.3.6.3: FIFO polled mode (FCR[0] = 0, IER = 0): software follows
 * the transmitter by LSR[5] TX_FIFO_E / LSR[6] TX_SR_E and the receiver by
 * LSR[0] RX_FIFO_E (sheet 244 UART_LSR), no interrupt.
 */
static void test_polled_mode(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x00);
    wr(t, IER, 0x00);
    wr(t, MCR, 0x10);
    g_assert_cmphex(rd(t, LSR) & 0x61, ==, 0x60);
    wr(t, THR, 'p');
    g_assert_cmphex(rd(t, LSR) & 0x40, ==, 0);  /* shifting */
    g_assert_cmphex(temt_after(t, 95000), ==, 0x40);
    g_assert_cmphex(rd(t, LSR) & 0x61, ==, 0x61);
    g_assert_false(irq(t));
    g_assert_cmphex(rd(t, RHR), ==, 'p');
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);
    g_assert_false(irq(t));
    t_end(t);
}

/*
 * TRM 12.1.6 (TRM 12.1.6.3.3.1): the
 * receiver and the transmitter are both on after reset (ECR[4] TX_EN and
 * ECR[3] RX_EN reset 1, sheet 244 UART_ECR), and each side is disabled
 * and enabled again through ECR without touching the other: with the
 * transmitter off the receiver still takes characters, with the receiver
 * off the transmitter still sends.
 */
static void test_ecr_sides(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;
    int i;

    g_assert(t);
    g_assert_cmphex(rd(t, ECR) & 0x18, ==, 0x18);
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    ser_drain(t);

    /* after reset, no ECR write: both sides work */
    wr(t, THR, 'a');
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'a');
    ser_send1(t, 'b');
    g_assert_cmpuint(wait_rxlvl(t, 1), ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 'b');

    /* transmitter off, receiver on */
    wr(t, ECR, 0x08);
    wr(t, THR, 'c');
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 50, 1000000), ==, 0);
    g_assert_cmpuint(rd(t, TXLVL), ==, 1);
    ser_send1(t, 'd');
    g_assert_cmpuint(wait_rxlvl(t, 1), ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 'd');

    /*
     * receiver off, transmitter on: the held 'c' goes. The far end of this
     * run is a line that does not wait (FAR_END_OPT): 'e' passes on RX
     * while the receiver is off (its start bit shows in SSR[1] with the
     * SCR[4] wake-up enable, 12.1.6.3.5.1.2) and is not stored.
     */
    wr(t, ECR, 0x10);
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'c');
    wr(t, SCR, 0x10);
    g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0);
    ser_send1(t, 'e');
    for (i = 0; i < 5000 && !(rd(t, SSR) & 0x02); i++) {
        g_usleep(1000);
    }
    g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0x02);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);
    wr(t, SCR, 0x00);

    /* receiver on again: it takes the next character */
    wr(t, ECR, 0x18);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    ser_send1(t, 'f');
    g_assert_cmpuint(wait_rxlvl(t, 1), ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, 'f');
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    t_end(t);
}

/*
 * TRM 12.1.6 (TRM 12.1.6.3.8.1.3.3.1): XOFF detection sets
 * the XOFF interrupt (IIR[4]) only when IER[5] enables it; the halt of the
 * transmitter does not depend on IER[5]. EFR[1:0] = 2 (RX compares
 * XON1/XOFF1, Table 12-88), IER = 0: XOFF1 halts the transmitter with no
 * interrupt, XON1 resumes it.
 */
static void test_xoff_no_irq(void)
{
    T *t = t_start_ser(true);
    uint8_t c = 0;

    g_assert(t);
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x02, 0x11, 0x13, 0x21, 0x23);
    wr(t, IER, 0x00);
    ser_drain(t);
    ser_send1(t, 0x13);
    ser_send1(t, 'q');              /* in order: XOFF1 is taken first */
    g_assert_cmpuint(wait_rxlvl(t, 1), ==, 1);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    wr(t, THR, 'Z');
    g_assert_cmpuint(ser_recv_step(t, &c, 1, 50, 1000000), ==, 0);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_cmphex(rd(t, RHR), ==, 'q');
    ser_send1(t, 0x11);
    g_assert_cmpuint(ser_recv(t, &c, 1), ==, 1);
    g_assert_cmphex(c, ==, 'Z');
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    g_assert_cmphex(rd(t, LSR) & 0x01, ==, 0);  /* flow chars not stored */
    t_end(t);
}

/*
 * TRM 12.1.6 (TRM 12.1.6.3.8.1.3.7.1, EFR2[6] = 0):
 * the time-out counter runs only while the RX FIFO holds data, and RX
 * activity restarts it. In MCR[4] loopback at 115200 baud 8N1 a character
 * takes 86.7 us and the time-out is 4 x 8 + 12 = 44 bit times (382 us).
 */
static void test_rx_timeout_restart(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x01);               /* FIFO on, RX trigger 8 */
    wr(t, IER, 0x01);
    wr(t, MCR, 0x10);
    /* empty RX FIFO: an idle line gives no time-out */
    qtest_clock_step(t->qts, 10000000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);

    wr(t, THR, 'a');                /* arrives at about 87 us */
    qtest_clock_step(t->qts, 100000);
    g_assert_cmpuint(rd(t, RXLVL), ==, 1);
    qtest_clock_step(t->qts, 250000);           /* 350 us */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    wr(t, THR, 'b');                /* arrives at about 437 us */
    qtest_clock_step(t->qts, 200000);           /* 550 us */
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    /* 463 us after 'a' but only about 113 us after 'b' */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    qtest_clock_step(t->qts, 400000);           /* 950 us */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_TO);
    g_assert_true(irq(t));

    /* read out: the counter stops with the FIFO empty */
    g_assert_cmphex(rd(t, RHR), ==, 'a');
    g_assert_cmphex(rd(t, RHR), ==, 'b');
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    qtest_clock_step(t->qts, 10000000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    t_end(t);
}

/*
 * The IrDA SD/MODE output (TRM 12.1.6.2, Table 12-70 note 3; sheet
 * 243_UART0 UART_ACREG[6] SD_MOD): 0 sets the SD pin high, 1 sets it low;
 * the reset value 0 leaves it high. The pin is the instance's "sd" GPIO
 * out (true = high).
 */
static void test_sd_pin(void)
{
    T *t = t_start_ser(false);
    g_autofree char *path = NULL;

    g_assert(t);
    path = uart_path(t->u);
    qtest_irq_intercept_out_named(t->qts, path, "sd");
    wr(t, MDR1, 1);                             /* IrDA SIR */
    wr(t, ACREG, 0x40);
    g_assert_false(qtest_get_irq(t->qts, 0));   /* SD_MOD = 1: low */
    g_assert_cmphex(rd(t, ACREG) & 0x40, ==, 0x40);
    wr(t, ACREG, 0x00);
    g_assert_true(qtest_get_irq(t->qts, 0));    /* SD_MOD = 0: high */
    wr(t, ACREG, 0x40);
    g_assert_false(qtest_get_irq(t->qts, 0));
    wr(t, SYSC, 0x02);                          /* module reset */
    g_assert_cmphex(rd(t, ACREG), ==, 0x00);
    g_assert_true(qtest_get_irq(t->qts, 0));    /* reset value 0: high */
    t_end(t);
}

static int strict_run(void)
{
    (qtest_add_func)("j784s4-uart-behav/frame-time", test_frame_time);
    (qtest_add_func)("j784s4-uart-behav/tx-trigger-fcr-levels",
                     test_tx_trigger_fcr_levels);
    (qtest_add_func)("j784s4-uart-behav/disabled-mode-irqs",
                     test_disabled_mode_irqs);
    (qtest_add_func)("j784s4-uart-behav/rts-pin", test_rts_pin);
    (qtest_add_func)("j784s4-uart-behav/rts-halt-delay", test_rts_halt_delay);
    (qtest_add_func)("j784s4-uart-behav/dtr-pin", test_dtr_pin);
    (qtest_add_func)("j784s4-uart-behav/rs485-guard", test_rs485_guard);
    (qtest_add_func)("j784s4-uart-behav/swflow-tx-off-and-word",
                     test_swflow_tx_off_and_word);
    (qtest_add_func)("j784s4-uart-behav/dma-sequences", test_dma_sequences);
    (qtest_add_func)("j784s4-uart-behav/autobaud-lcr-unused",
                     test_autobaud_lcr_unused);
    (qtest_add_func)("j784s4-uart-behav/loopback-break", test_loopback_break);
    (qtest_add_func)("j784s4-uart-behav/break-receiver-off",
                     test_break_receiver_off);
    (qtest_add_func)("j784s4-uart-behav/lsr-errors-per-char",
                     test_lsr_errors_per_char);
    (qtest_add_func)("j784s4-uart-behav/mode-select-op", test_mode_select_op);
    (qtest_add_func)("j784s4-uart-behav/fcr-divisor-stopped",
                     test_fcr_divisor_stopped);
    (qtest_add_func)("j784s4-uart-behav/xon-any-flow-char",
                     test_xon_any_flow_char);
    (qtest_add_func)("j784s4-uart-behav/flow-xon2-xoff2",
                     test_flow_xon2_xoff2);
    (qtest_add_func)("j784s4-uart-behav/polled-mode", test_polled_mode);
    (qtest_add_func)("j784s4-uart-behav/ecr-sides", test_ecr_sides);
    (qtest_add_func)("j784s4-uart-behav/xoff-no-irq", test_xoff_no_irq);
    (qtest_add_func)("j784s4-uart-behav/rx-timeout-restart",
                     test_rx_timeout_restart);
    (qtest_add_func)("j784s4-uart-behav/sd-pin", test_sd_pin);
    return (g_test_run)();
}
