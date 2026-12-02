/*
 * QTest: TI J784S4 UARTs, behaviours of TRM 12.1.6
 * (TRM SPRUJ52E 12.1.6, rows H1, H4, H5, H8, H10) that no other case shows.
 * Expectations from TI's documents: TRM 12.1.6 and the register workbook
 * J784S4_Registers_Public_20250808 sheet 244 (243_UART0).
 *
 * Every case runs in MCR[4] loopback on the virtual clock, with no serial
 * line: a character written to THR comes back into the RX FIFO at the end
 * of its frame, so nothing here depends on the far end of a chardev.
 *
 * The helpers (machine start, register access modes, the GIC inputs) are
 * those of indep/uart-indep-test.c, compiled in as
 * j784s4-uart-doc-behav-test.c does; that file's own cases are not
 * registered here.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>

static void t4_skip(const char *path, void (*fn)(void));
static int t4_run(void);

#define qtest_add_func(p, f) t4_skip((p), (f))
#define g_test_run() t4_run()
#include "indep/uart-indep-test.c"
#undef g_test_run
#undef qtest_add_func

/* The independent cases are registered by their own binaries */
static void t4_skip(const char *path, void (*fn)(void))
{
    (void)path;
    (void)fn;
}

/* The QOM path of an instance of uarts[] (hw/arm/ti-j784s4.c) */
static char *t4_uart_path(const Uart *u)
{
    int i = u - uarts;

    if (i < 10) {
        return g_strdup_printf("/machine/soc/main-uart[%d]", i);
    }
    return g_strdup(i == 10 ? "/machine/soc/mcu-uart0" :
                    "/machine/soc/wkup-uart0");
}

/*
 * A bit at divisor 26 of the 48 MHz functional clock (12.1.6.3.8.1.2):
 * 16 x 26 / 48 MHz = 8.667 us in the 16x mode, 13 x 26 / 48 MHz = 7.042 us
 * in the 13x mode. A frame of 8N1 is 10 bits.
 */
#define T4_BIT16_NS 8667
#define T4_BIT13_NS 7042

/* The DMA request line n ("dma-req" of the instance, intercepted) */
static bool t4_dreq(T *t, int n)
{
    (void)rd(t, SPR);           /* flush pending notifications */
    return qtest_get_irq(t->qts, n);
}

/*
 * Send n characters through the loopback (first, first + 1, ...) and let
 * their frames pass: they are then in the RX FIFO (or RHR).
 */
static void t4_loop_in(T *t, unsigned n, uint8_t first, int64_t bit_ns)
{
    for (unsigned i = 0; i < n; i++) {
        wr(t, THR, (uint8_t)(first + i));
    }
    qtest_clock_step(t->qts, n * 10 * bit_ns + 4000);
}

/*
 * One 8N1 character through the loopback, at bit_ns per bit: LSR[6]
 * TX_SR_E is 0 until the end of the 10-bit frame and 1 after it, the
 * character is then in the RX FIFO with no error flagged, and RHR gives
 * it back.
 */
static void t4_xfer(T *t, uint8_t ch, int64_t bit_ns)
{
    int64_t frame = 10 * bit_ns;
    uint32_t lsr;

    g_assert_cmphex(rd(t, LSR) & 0x40, ==, 0x40);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    wr(t, THR, ch);
    qtest_clock_step(t->qts, frame - 2000);
    g_assert_cmphex(rd(t, LSR) & 0x40, ==, 0);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    qtest_clock_step(t->qts, 4000);
    lsr = rd(t, LSR);
    /* TX_SR_E, TX_FIFO_E, RX_FIFO_E set; no overrun, parity, framing, break */
    g_assert_cmphex(lsr & 0xff, ==, 0x61);
    g_assert_cmpuint(rd(t, RXLVL), ==, 1);
    g_assert_cmphex(rd(t, RHR), ==, ch);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
}

/*
 * H1 (12.1.6.3.6.4.1): the TX DMA disable sequence from DMA mode 3 (TX
 * only: SCR[0] = 1, SCR[2:1] = 11). With the TX FIFO below its threshold
 * and the RX FIFO at its trigger, mode 1 requests on both lines (TX on
 * UART_nDMA_REQ[0], RX on [1]); mode 3 keeps the TX request alone. The
 * sequence then runs as from mode 1: FCR[3] = 0, FCR[2:1] = 11,
 * SCR[2:1] = 10, FCR[2:1] = 11, and at the end SCR[2:1] = 00 (no DMA: no
 * request at all, whatever the FIFOs hold) or SCR[2:1] = 10 kept (RX
 * only: no TX request, the RX one on REQ[0] once the RX FIFO is at its
 * trigger, gone after the trigger's number of RHR reads).
 */
static void test_dma_disable_from_mode3(void)
{
    T *t = t_start(U0);
    g_autofree char *path = t4_uart_path(U0);
    int i;

    qtest_irq_intercept_out_named(t->qts, path, "dma-req");
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);                           /* FIFO on, RX trigger 8 */
    wr(t, MCR, 0x10);
    for (int end = 0; end < 2; end++) {
        g_test_message("sequence ending with SCR[2:1] = %s",
                       end ? "10" : "00");
        g_assert_false(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
        t4_loop_in(t, 8, 0x30, T4_BIT16_NS);
        g_assert_cmpuint(rd(t, RXLVL), ==, 8);
        g_assert_false(t4_dreq(t, 0));          /* no DMA mode yet */
        g_assert_false(t4_dreq(t, 1));
        wr(t, SCR, 0x03);                       /* mode 1: TX and RX */
        g_assert_true(t4_dreq(t, 0));
        g_assert_true(t4_dreq(t, 1));

        wr(t, SCR, 0x07);                       /* mode 3: the start state */
        g_assert_true(t4_dreq(t, 0));           /* TX request */
        g_assert_false(t4_dreq(t, 1));          /* RX has none */
        wr(t, FCR, 0x01);                       /* FCR[3] = 0 */
        g_assert_true(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
        wr(t, FCR, 0x07);                       /* FCR[2:1] = 11 */
        g_assert_cmpuint(rd(t, RXLVL), ==, 0);
        g_assert_true(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
        wr(t, SCR, 0x05);                       /* SCR[2:1] = 10: RX only */
        g_assert_false(t4_dreq(t, 0));          /* the TX request is gone */
        g_assert_false(t4_dreq(t, 1));
        wr(t, FCR, 0x07);                       /* FCR[2:1] = 11 */
        g_assert_false(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
        if (!end) {
            wr(t, SCR, 0x01);                   /* SCR[2:1] = 00: no DMA */
            g_assert_false(t4_dreq(t, 0));
            g_assert_false(t4_dreq(t, 1));
            /* and none comes back with the RX FIFO at its trigger */
            t4_loop_in(t, 8, 0x40, T4_BIT16_NS);
            g_assert_cmpuint(rd(t, RXLVL), ==, 8);
            g_assert_false(t4_dreq(t, 0));
            g_assert_false(t4_dreq(t, 1));
            /* back to the state before the sequence, for the second end */
            wr(t, SCR, 0x00);
            wr(t, FCR, 0x07);
            continue;
        }
        /* SCR[2:1] = 10 kept: the RX request alone, on REQ[0] */
        t4_loop_in(t, 7, 0x50, T4_BIT16_NS);
        g_assert_cmpuint(rd(t, RXLVL), ==, 7);
        g_assert_false(t4_dreq(t, 0));          /* TX idle, yet no request */
        t4_loop_in(t, 1, 0x57, T4_BIT16_NS);
        g_assert_cmpuint(rd(t, RXLVL), ==, 8);
        g_assert_true(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
        for (i = 0; i < 8; i++) {
            g_assert_true(t4_dreq(t, 0));
            g_assert_cmphex(rd(t, RHR), ==, 0x50 + i);
        }
        g_assert_false(t4_dreq(t, 0));
        g_assert_false(t4_dreq(t, 1));
    }
    t_end(t);
}

/*
 * H4 (12.1.6.3.7.2.1, Table 12-83): the UART function uses only the
 * registers of the table. The frame-length registers at 28h-34h (TXFLL,
 * TXFLH, RXFLL, RXFLH), BLR, ACREG, EBLR and CFPS belong to IrDA and CIR:
 * with all of them written to non-reset values a UART 16x transfer is as
 * before, the same frame time on the line, the same character received,
 * no status flagged.
 */
static void test_ir_regs_no_uart_effect(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    for (i = 0; i < 4; i++) {
        t4_xfer(t, 0xa5 ^ (i * 0x11), T4_BIT16_NS);
    }

    wr(t, TXFLL, 0xff);
    wr(t, TXFLH, 0x1f);
    wr(t, RXFLL, 0xff);
    wr(t, RXFLH, 0x0f);
    wr(t, BLR, 0x00);           /* reset 40h (XBOF_TYPE) */
    wr(t, ACREG, 0xf2);         /* PULSE_TYPE, SD_MOD, DIS_IR_RX, */
                                /* DIS_TX_UNDERRUN, ABORT_EN; reset 00h */
    wr(t, EBLR, 0xff);          /* reset 00h */
    wr(t, CFPS, 0x01);          /* reset 69h */
    g_assert_cmphex(rd(t, BLR), ==, 0x00);
    g_assert_cmphex(rd(t, ACREG), ==, 0xf2);
    g_assert_cmphex(rd(t, EBLR), ==, 0xff);
    g_assert_cmphex(rd(t, CFPS), ==, 0x01);

    for (i = 0; i < 4; i++) {
        t4_xfer(t, 0xa5 ^ (i * 0x11), T4_BIT16_NS);
    }
    /* the FIFO still takes a run of characters, in order */
    t4_loop_in(t, 16, 0x60, T4_BIT16_NS);
    g_assert_cmpuint(rd(t, RXLVL), ==, 16);
    for (i = 0; i < 16; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 0x60 + i);
    }
    g_assert_cmphex(rd(t, LSR) & 0xff, ==, 0x60);
    t_end(t);
}

/*
 * H5 (12.1.6.3.7.2.1, Table 12-83: UART_MDR1 [2:0]): of MDR1 only
 * MODE_SELECT applies to the UART function. Bits 7:3 (FRAME_END_MODE,
 * SIP_MODE, SCT, SET_TXIR, IR_SLEEP) set do nothing in a UART mode:
 * MDR1 = F8h transfers as MDR1 = 00h (16x: a bit is 16 x divisor clocks)
 * and MDR1 = FBh as MDR1 = 03h (13x: 13 x divisor clocks).
 */
static void test_mdr1_ir_bits_no_uart_effect(void)
{
    static const struct {
        uint8_t mdr1;
        int64_t bit_ns;
    } m[] = {
        { 0x00, T4_BIT16_NS },
        { 0xf8, T4_BIT16_NS },
        { 0x03, T4_BIT13_NS },
        { 0xfb, T4_BIT13_NS },
    };
    T *t = t_start(U0);

    for (size_t k = 0; k < ARRAY_SIZE(m); k++) {
        g_test_message("MDR1 = %02x", m[k].mdr1);
        setup_uart(t, DIV_115200, m[k].mdr1);
        g_assert_cmphex(rd(t, MDR1), ==, m[k].mdr1);
        wr(t, FCR, 0x07);
        wr(t, MCR, 0x10);
        for (int i = 0; i < 3; i++) {
            t4_xfer(t, 0x3c + i + 0x40 * k, m[k].bit_ns);
        }
        /* a run through the FIFO, in order, nothing flagged */
        t4_loop_in(t, 8, 0x80 + 8 * k, m[k].bit_ns);
        g_assert_cmpuint(rd(t, RXLVL), ==, 8);
        for (int i = 0; i < 8; i++) {
            g_assert_cmphex(rd(t, RHR), ==, 0x80 + 8 * k + i);
        }
        g_assert_cmphex(rd(t, LSR) & 0xff, ==, 0x60);
    }
    t_end(t);
}

/*
 * H8 (12.1.6.3.7.2.3, Table 12-85): the CIR function has no RHR, the
 * operational-mode read of offset 0 is no register, only THR is there for
 * writes. The model follows the table (its choice where TI's CIR
 * reception text, 12.1.6.3.8.4.2.3, has received data go to the RX FIFO:
 * the HW-VERIFY mark at the read in hw/char/ti-am64-uart.c): in CIR mode
 * (MDR1 = 6), with a character left in the RX FIFO from a UART mode, a
 * read of offset 0 gives 0 and takes nothing, RXFIFO_LVL stays; back in
 * the UART mode RHR gives the character.
 */
static void test_cir_no_rhr(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    t4_loop_in(t, 2, 0x5a, T4_BIT16_NS);
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);

    wr(t, MDR1, 0x06);                          /* CIR */
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    for (i = 0; i < 3; i++) {
        g_assert_cmphex(rd(t, RHR), ==, 0);
        g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    }
    /* configuration mode A: offset 0 is DLL in CIR mode too */
    mode_a(t);
    g_assert_cmphex(rd(t, DLL), ==, DIV_115200);
    mode_op(t);
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);

    wr(t, MDR1, 0x00);                          /* UART 16x again */
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    g_assert_cmphex(rd(t, RHR), ==, 0x5a);
    g_assert_cmphex(rd(t, RHR), ==, 0x5b);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    t_end(t);
}

/*
 * H10 (12.1.6.3.8.1.3.7.1): with EFR2[6] = 0 an RHR read restarts the
 * time-out count. 8N1 at 115200 baud: the time-out is 4 x 8 + 12 = 44 bit
 * times, 381 us. Three characters below the RX trigger (8); the first is
 * read at about half the period: no time-out comes when a period has
 * passed since the last character, it comes a full period after the read
 * (IIR 0Ch, the line high). The second read, with the time-out pending
 * and a character left, resets it and starts the count again: IIR 0Ch
 * again a full period after that read.
 */
static void test_timeout_restart_on_rhr_read(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);                           /* FIFO on, RX trigger 8 */
    wr(t, MCR, 0x10);
    g_assert_cmphex(rd(t, EFR2) & 0x40, ==, 0);
    wr(t, IER, 0x01);                           /* RHR and time-out */
    /* the last character is in at most 10 us before the end of this step */
    t4_loop_in(t, 3, 0x41, T4_BIT16_NS);
    g_assert_cmpuint(rd(t, RXLVL), ==, 3);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);

    qtest_clock_step(t->qts, 190000);           /* about half the period */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    g_assert_cmphex(rd(t, RHR), ==, 0x41);      /* the read: count restarts */
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);

    /* 385 us or more after the last character, 195 us after the read */
    qtest_clock_step(t->qts, 195000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    qtest_clock_step(t->qts, 176000);           /* 371 us after the read */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    qtest_clock_step(t->qts, 20000);            /* 391 us after the read */
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_TO);
    g_assert_true(irq(t));

    /* a read with the time-out pending and data left: once more */
    g_assert_cmphex(rd(t, RHR), ==, 0x42);
    g_assert_cmpuint(rd(t, RXLVL), ==, 1);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    qtest_clock_step(t->qts, 371000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    qtest_clock_step(t->qts, 20000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_TO);
    g_assert_true(irq(t));

    /* the last read empties the FIFO: no time-out is left or comes */
    g_assert_cmphex(rd(t, RHR), ==, 0x43);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    qtest_clock_step(t->qts, 1000000);
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
    g_assert_false(irq(t));
    t_end(t);
}

static int t4_run(void)
{
    (qtest_add_func)("j784s4-uart-t4/dma-disable-from-mode3",
                     test_dma_disable_from_mode3);
    (qtest_add_func)("j784s4-uart-t4/ir-regs-no-uart-effect",
                     test_ir_regs_no_uart_effect);
    (qtest_add_func)("j784s4-uart-t4/mdr1-ir-bits-no-uart-effect",
                     test_mdr1_ir_bits_no_uart_effect);
    (qtest_add_func)("j784s4-uart-t4/cir-no-rhr", test_cir_no_rhr);
    (qtest_add_func)("j784s4-uart-t4/timeout-restart-on-rhr-read",
                     test_timeout_restart_on_rhr_read);
    return (g_test_run)();
}
