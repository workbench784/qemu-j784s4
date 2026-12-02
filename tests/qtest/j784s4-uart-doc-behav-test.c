/*
 * QTest: TI J784S4 UARTs, behaviours of TRM SPRUJ52E
 * 12.1.6.1-12.1.6.3 that no
 * other case shows. Expectations from TI's documents: TRM 12.1.6 and the
 * register workbook J784S4_Registers_Public_20250808 sheet 244 (243_UART0).
 *
 * The helpers (machine start, the far end of serial_hd(0)'s instance as a
 * unix socket, the GIC inputs, register access modes) are those of
 * indep/uart-indep-test.c, compiled in as j784s4-uart-behav-test.c does;
 * that file's own cases are not registered here (they run in
 * uart-indep-test and, strict, in j784s4-uart-behav-test).
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>

static void doc_skip(const char *path, void (*fn)(void));
static int doc_run(void);

#define qtest_add_func(p, f) doc_skip((p), (f))
#define g_test_run() doc_run()
#include "indep/uart-indep-test.c"
#undef g_test_run
#undef qtest_add_func

/* The independent cases are registered by their own binaries */
static void doc_skip(const char *path, void (*fn)(void))
{
    (void)path;
    (void)fn;
}

/* The QOM path of an instance of uarts[] (hw/arm/ti-j784s4.c) */
static char *doc_uart_path(const Uart *u)
{
    int i = u - uarts;

    if (i < 10) {
        return g_strdup_printf("/machine/soc/main-uart[%d]", i);
    }
    return g_strdup(i == 10 ? "/machine/soc/mcu-uart0" :
                    "/machine/soc/wkup-uart0");
}

/* Let the main loop take what the far end sent (real time, no clock step) */
static void doc_settle(T *t, int ms)
{
    for (int i = 0; i < ms; i++) {
        (void)rd(t, SPR);
        g_usleep(1000);
    }
}

/*
 * TRM 12.1.6.3.8.1.3.3.1: once the XOFF character is received the
 * transmission stops after the character being sent completes. At 300
 * baud (divisor 10000) an 8N1 character takes 33.3 ms: 'a' is in the shift
 * register and 'b' in the TX FIFO when XOFF1 arrives (EFR[1:0] = 2, Table
 * 12-88); 'a' still goes out, 'b' waits for XON1. The XOFF interrupt
 * (IER[5], IIR 10h, Table 12-72) shows that XOFF1 was taken.
 */
static void test_xoff_after_char(void)
{
    T *t = t_start_ser(false);
    uint8_t c[2] = { 0, 0 };

    g_assert(t);
    setup_uart(t, DIV_300, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x02, 0x11, 0x13, 0x21, 0x23);  /* RX XON1/XOFF1 */
    wr(t, IER, 0x20);
    wr(t, THR, 'a');
    wr(t, THR, 'b');
    g_assert_cmphex(rd(t, LSR) & 0x40, ==, 0);      /* 'a' shifting */
    g_assert_cmpuint(rd(t, TXLVL), ==, 1);
    ser_send1(t, 0x13);
    g_assert_cmphex(wait_iir(t, IIR_XOFF, 1000), ==, IIR_XOFF);
    /* 100 ms of line time: 'a' completes, 'b' stays in the TX FIFO */
    g_assert_cmpuint(ser_recv_step(t, c, 2, 10, 10000000), ==, 1);
    g_assert_cmphex(c[0], ==, 'a');
    g_assert_cmpuint(rd(t, TXLVL), ==, 1);
    g_assert_cmphex(rd(t, LSR) & 0x60, ==, 0);
    ser_send1(t, 0x11);
    g_assert_cmphex(wait_iir(t, IIR_NONE, 1000), ==, IIR_NONE);
    g_assert_cmpuint(ser_recv(t, c, 1), ==, 1);
    g_assert_cmphex(c[0], ==, 'b');
    g_assert_cmphex(rd(t, LSR) & 0x60, ==, 0x60);    /* all sent */
    t_end(t);
}

/*
 * E9 (with E7, E8), TRM 12.1.6.3.8.1.3.4: in autobaud (MDR1 = 2) nothing
 * before a valid AT is stored and no interrupt comes; the AT raises the
 * interrupt, and interrupt activity goes on for each character after it
 * (TI recommends the RHR interrupt). RX trigger 1 (SCR[7] RX_TRIG_GRANU1,
 * TLR[7:4]:FCR[7:6] = 1, Table 12-76): the RHR interrupt (IIR 04h) per
 * character. After the final CR the state machine waits for the next AT,
 * and a/ (repeat the last command) is stored.
 */
static void test_autobaud_irq_after_at(void)
{
    T *t = t_start_ser(true);
    static const char after[] = "1\r";

    g_assert(t);
    setup_uart(t, DIV_115200, 2);
    wr(t, SCR, 0x80);
    wr(t, FCR, 0x41);
    wr(t, IER, 0x01);
    ser_send(t, "zz", 2);
    doc_settle(t, 50);
    g_assert_cmpuint(rd(t, RXLVL), ==, 0);
    g_assert_false(irq(t));
    ser_send(t, "AT", 2);
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_RHR);
    g_assert_cmphex(rd(t, RHR), ==, 'A');
    g_assert_cmphex(rd(t, RHR), ==, 'T');
    g_assert_false(irq(t));
    for (int i = 0; after[i]; i++) {
        ser_send1(t, after[i]);
        g_assert_cmpuint(wait_rxlvl(t, 1), ==, 1);
        g_assert_true(irq(t));
        g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_RHR);
        g_assert_cmphex(rd(t, RHR), ==, (uint8_t)after[i]);
        g_assert_false(irq(t));
    }
    /* after the CR: q is not stored, a/ is */
    ser_send(t, "qa/", 3);
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    doc_settle(t, 20);
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, RHR), ==, 'a');
    g_assert_cmphex(rd(t, RHR), ==, '/');
    g_assert_false(irq(t));
    t_end(t);
}

/*
 * TRM 12.1.6.3.8.1.3.4: MDR1 MODE_SELECT to 7 (reset state) and then
 * to 2 starts a new AT detection: UASR is cleared and a character is no
 * longer taken as data of the last command; 7 and then 0 sets the standard
 * UART mode, where every character is stored.
 */
static void test_autobaud_restart(void)
{
    T *t = t_start_ser(false);

    g_assert(t);
    setup_uart(t, DIV_115200, 2);
    wr(t, FCR, 0x07);
    ser_send(t, "ATx", 3);
    g_assert_cmpuint(wait_rxlvl(t, 3), ==, 3);
    g_assert_cmphex(rd(t, RHR), ==, 'A');
    g_assert_cmphex(rd(t, RHR), ==, 'T');
    g_assert_cmphex(rd(t, RHR), ==, 'x');       /* data of the command */
    mode_a(t);
    g_assert_cmphex(rd(t, UASR), !=, 0);
    mode_op(t);

    wr(t, MDR1, 7);
    wr(t, MDR1, 2);
    mode_a(t);
    g_assert_cmphex(rd(t, UASR), ==, 0);
    mode_op(t);
    ser_send(t, "yat", 3);                      /* y: before the new AT */
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    doc_settle(t, 20);
    g_assert_cmpuint(rd(t, RXLVL), ==, 2);
    g_assert_cmphex(rd(t, RHR), ==, 'a');
    g_assert_cmphex(rd(t, RHR), ==, 't');
    mode_a(t);
    g_assert_cmphex(rd(t, UASR), !=, 0);
    mode_op(t);

    wr(t, MDR1, 7);
    wr(t, MDR1, 0);                             /* standard UART 16x */
    ser_send(t, "yz", 2);
    g_assert_cmpuint(wait_rxlvl(t, 2), ==, 2);
    g_assert_cmphex(rd(t, RHR), ==, 'y');
    g_assert_cmphex(rd(t, RHR), ==, 'z');
    t_end(t);
}

/*
 * TRM 12.1.6.3.5.1.2 and sheet 244 UART_SCR[4]
 * RX_CTS_DSR_WAKE_UP_ENABLE / UART_SSR[1]: with SCR[4] = 1 a falling edge
 * of the CTS* or DSR* pin (the input going active, the instance's "cts" /
 * "dsr" property going true) sets SSR[1] and raises the interrupt; IIR is
 * not modified; only SCR[4] = 0 clears it. A rising edge (input going
 * inactive) is no wake-up event. MAIN UART0 has DSR* (12.1.6.1.1).
 */
static void test_wakeup_cts_dsr(void)
{
    static const char *const in[2] = { "dsr", "cts" };
    T *t = t_start_irq(U0);
    g_autofree char *path = doc_uart_path(U0);

    setup_uart(t, DIV_115200, 0);
    for (int i = 0; i < 2; i++) {
        g_test_message("%s", in[i]);
        qtest_qom_set_bool(t->qts, path, in[i], false);
        wr(t, SCR, 0x10);
        g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0);
        g_assert_false(irq(t));
        qtest_qom_set_bool(t->qts, path, in[i], true);  /* pin falls */
        g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0x02);
        g_assert_true(irq(t));
        g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_NONE);
        (void)rd(t, MSR);
        qtest_qom_set_bool(t->qts, path, in[i], false); /* pin rises */
        g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0x02);  /* kept */
        g_assert_true(irq(t));
        wr(t, SCR, 0x00);
        g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0);
        g_assert_false(irq(t));
        /* the input going inactive is no wake-up event */
        qtest_qom_set_bool(t->qts, path, in[i], true);
        wr(t, SCR, 0x10);
        qtest_qom_set_bool(t->qts, path, in[i], false);
        g_assert_cmphex(rd(t, SSR) & 0x02, ==, 0);
        g_assert_false(irq(t));
        wr(t, SCR, 0x00);
        (void)rd(t, MSR);
    }
    t_end(t);
}

/*
 * TRM 12.1.6.3.8.1.3.7.2: the time-out counter (and the break)
 * apply to UART modes only, not to IrDA/CIR. EFR2[6] TIMEOUT_BEHAVE makes
 * the time-out periodic even with an empty RX FIFO (12.1.6.3.8.1.3.7.1),
 * here every 100 bit times (TIMEOUTL, 868 us at 115200): in IrDA SIR mode
 * (MDR1 = 1) no time-out interrupt comes; in UART 16x mode it does (IIR
 * 0Ch with IER[0]).
 */
static void test_timeout_uart_only(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 1);               /* IrDA SIR */
    wr(t, TOL, 100);
    wr(t, TOH, 0);
    wr(t, EFR2, 0x40);
    wr(t, FCR, 0x01);
    wr(t, IER, 0x01);
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(t->qts, 1000000);
        g_assert_false(irq(t));
        g_assert_cmphex(rd(t, IIR) & 0x3f, ==, 0x00);   /* IIR_IRDA: none */
    }
    wr(t, MDR1, 0);                             /* UART 16x */
    (void)rd(t, IIR);
    qtest_clock_step(t->qts, 2000000);
    g_assert_true(irq(t));
    g_assert_cmphex(rd(t, IIR) & 0x3f, ==, IIR_TO);
    t_end(t);
}

static int doc_run(void)
{
    (qtest_add_func)("j784s4-uart-doc-behav/xoff-after-char",
                     test_xoff_after_char);
    (qtest_add_func)("j784s4-uart-doc-behav/autobaud-irq-after-at",
                     test_autobaud_irq_after_at);
    (qtest_add_func)("j784s4-uart-doc-behav/autobaud-restart",
                     test_autobaud_restart);
    (qtest_add_func)("j784s4-uart-doc-behav/wakeup-cts-dsr",
                     test_wakeup_cts_dsr);
    (qtest_add_func)("j784s4-uart-doc-behav/timeout-uart-only",
                     test_timeout_uart_only);
    return (g_test_run)();
}
