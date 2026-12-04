/*
 * QTests for the J784S4 UARTs' functions beyond the 16550 core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_uart8 (serial_hd(0)) on two named pipes. Per function of TRM
 * SPRUJ52E 12.1.6 and sheet 243_UART0: module disable (MDR1 = 7) and
 * ECR's enables and resets; the RX timeout (4 x word length + 12 bits,
 * TIMEOUTH:L, 13x and FREQ_SEL oversampling); autobaud (MDR1 = 2, UASR);
 * software flow control with sequential characters (EFR[1:0] = 3), the
 * special character (EFR[5]) and the XOFF interrupt (IER[5]); the CTS and
 * RTS interrupts (IER[7:6]); the wake-up interrupt (SCR[4], SSR[1]); the
 * FIFO-empty interrupts (IER2, ISR2) and RHR_IT_DIS; the DMA request
 * lines (FCR[3], SCR[2:0], TX_DMA_THRESHOLD); word length and bit order
 * on the line (LCR[1:0], EFR2[0]) and RHR overrun (EFR2[1]); RS-485
 * direction on the RTS* pin (MDR3[4:3]); the IrDA/CIR stub; FCR[5:4]
 * behind EFR[4]; the transmitter's pace (LSR TX_SR_E, SCR[3], TIMEGUARD)
 * and "tx-pacing=off"; the modem inputs (MSR, its change bits, the modem
 * status and DSR interrupts, loopback); RX overrun on a line that doesn't
 * wait ("rx-overrun=on"); a transfer in loopback read as TI Linux's
 * 8250_omap reads it, at five line speeds, and loopback cleared with
 * bytes still queued (L2, TI's serialcheck).
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "libqos/libqos.h"

#define MACHINE_ARGS    "-machine j784s4-evm"
#define UART8_PATH      "/machine/soc/main-uart[8]"
#define B8              0x02880000ULL   /* main_uart8 */
#define UART0_PATH      "/machine/soc/main-uart[0]"

/* the instance under test: main_uart8, main_uart0 for the modem inputs */
static uint64_t B = B8;

enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, IER = 0x04, DLH = 0x04,
    IIR = 0x08, FCR = 0x08, EFR = 0x08, LCR = 0x0c, MCR = 0x10,
    XON1 = 0x10, LSR = 0x14, XON2 = 0x14, TCR = 0x18, XOFF1 = 0x18,
    TLR = 0x1c, XOFF2 = 0x1c, MDR1 = 0x20, UASR = 0x38, SCR = 0x40,
    SSR = 0x44, RXFIFO_LVL = 0x64, TXFIFO_LVL = 0x68, IER2 = 0x6c,
    ISR2 = 0x70, FREQ_SEL = 0x74, MDR3 = 0x80, TX_DMA_THRESHOLD = 0x84,
    EFR2 = 0x8c, ECR = 0x90, TIMEOUTL = 0x98, TIMEOUTH = 0x9c,
    MSR = 0x18, TIMEGUARD = 0x94,
};

typedef struct Pipes {
    QTestState *qts;
    char *dir, *path;
    int in, out;                /* QEMU's RX, QEMU's TX */
} Pipes;

static void wb(QTestState *qts, unsigned off, uint8_t v)
{
    qtest_writel(qts, B + off, v);
}

static uint8_t rb(QTestState *qts, unsigned off)
{
    return qtest_readl(qts, B + off);
}

static void pipes_open(Pipes *p, const char *extra)
{
    g_autofree char *in = NULL, *out = NULL;

    p->dir = g_dir_make_tmp("j784s4-uart-XXXXXX", NULL);
    g_assert(p->dir);
    p->path = g_strdup_printf("%s/con", p->dir);
    in = g_strdup_printf("%s.in", p->path);
    out = g_strdup_printf("%s.out", p->path);
    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    p->qts = qtest_initf(MACHINE_ARGS " -chardev pipe,id=con,path=%s "
                         "-serial chardev:con %s", p->path, extra);
    p->in = open(in, O_WRONLY | O_NONBLOCK);
    p->out = open(out, O_RDONLY | O_NONBLOCK);
    g_assert_cmpint(p->in, >=, 0);
    g_assert_cmpint(p->out, >=, 0);
}

static void pipes_close(Pipes *p)
{
    g_autofree char *in = g_strdup_printf("%s.in", p->path);
    g_autofree char *out = g_strdup_printf("%s.out", p->path);

    close(p->in);
    close(p->out);
    qtest_quit(p->qts);
    unlink(in);
    unlink(out);
    rmdir(p->dir);
    g_free(p->dir);
    g_free(p->path);
}

/* 115200 8N1 (divisor 26 from 3 MHz), 16x mode, FIFO as asked */
static void uart_up(QTestState *qts, bool fifo)
{
    wb(qts, LCR, 0x80);
    wb(qts, DLL, 26);
    wb(qts, DLH, 0);
    wb(qts, LCR, 0xbf);
    wb(qts, EFR, 0x10);             /* ENHANCED_EN */
    wb(qts, LCR, 0x03);
    if (fifo) {
        wb(qts, FCR, 0x07);
    }
    wb(qts, MDR1, 0);
}

/* EFR and the XON/XOFF characters, behind LCR = 0xBF */
static void conf_b(QTestState *qts, uint8_t efr, uint8_t xon1, uint8_t xon2,
                   uint8_t xoff1, uint8_t xoff2)
{
    uint8_t lcr = rb(qts, LCR);

    wb(qts, LCR, 0xbf);
    wb(qts, EFR, efr);
    wb(qts, XON1, xon1);
    wb(qts, XON2, xon2);
    wb(qts, XOFF1, xoff1);
    wb(qts, XOFF2, xoff2);
    wb(qts, LCR, lcr);
}

static void feed(Pipes *p, const char *s, size_t n)
{
    g_assert_cmpint(write(p->in, s, n), ==, n);
}

/*
 * The bound of every wait for a character through the chardev pipes. A
 * character is moved by QEMU's main loop (the pipe's read handler), which
 * runs in wall time whenever QEMU's process gets the CPU: on a loaded
 * host that may be seconds. The bound is only reached when the character
 * never comes, so it is generous (the test's meson timeout is 90 s).
 */
#define WAIT_S              60

/* Let the main loop take input until the RX FIFO holds @want (or WAIT_S) */
static unsigned settle(Pipes *p, unsigned want)
{
    gint64 deadline = g_get_monotonic_time() + WAIT_S * G_USEC_PER_SEC;
    unsigned lvl;

    while ((lvl = rb(p->qts, RXFIFO_LVL)) != want &&
           g_get_monotonic_time() < deadline) {
        g_usleep(1000);
    }
    for (int i = 0; i < 30; i++) {
        g_usleep(1000);
        lvl = rb(p->qts, RXFIFO_LVL);
    }
    return lvl;
}

static size_t drain_out(Pipes *p, uint8_t *buf, size_t max, size_t want)
{
    gint64 deadline = g_get_monotonic_time() + (want ? WAIT_S : 0.2) *
                      G_USEC_PER_SEC;
    size_t got = 0;

    while (got < max && g_get_monotonic_time() < deadline) {
        ssize_t r = read(p->out, buf + got, max - got);

        if (r > 0) {
            got += r;
        } else if (want && got >= want) {
            break;
        } else {
            /* a character takes its time on the line (87 us at 115200) */
            qtest_clock_step(p->qts, 100000);
            g_usleep(1000);
        }
    }
    return got;
}

static void read_fifo(Pipes *p, char *buf, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        buf[i] = rb(p->qts, RHR);
    }
    buf[n] = 0;
}

/*
 * Wait (real time, up to WAIT_S) for LSR bits; an LSR read clears OE, so
 * return it. Fed input reaches the UART when QEMU's main loop reads the
 * pipe: on a loaded host that can take longer than a fixed sleep.
 */
static uint8_t wait_lsr(Pipes *p, uint8_t mask)
{
    gint64 deadline = g_get_monotonic_time() + WAIT_S * G_USEC_PER_SEC;
    uint8_t lsr;

    while (((lsr = rb(p->qts, LSR)) & mask) != mask &&
           g_get_monotonic_time() < deadline) {
        g_usleep(1000);
    }
    return lsr;
}

/* MDR1 = 7 (reset): TX held, RX off; MDR1 = 0: both go */
static void test_mdr1_disable(void)
{
    Pipes p;
    uint8_t buf[8];

    pipes_open(&p, "");
    wb(p.qts, LCR, 0x03);
    wb(p.qts, FCR, 0x07);
    g_assert_cmphex(rb(p.qts, MDR1), ==, 7);
    wb(p.qts, THR, 'a');
    wb(p.qts, THR, 'b');
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 2);
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    feed(&p, "xy", 2);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    wb(p.qts, MDR1, 0);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmpmem(buf, 2, "ab", 2);
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x60);
    g_assert_cmpuint(settle(&p, 2), ==, 2);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'x');
    g_assert_cmphex(rb(p.qts, RHR), ==, 'y');
    pipes_close(&p);
}

/* ECR: TX_EN/RX_EN stop and start, TX_RST/RX_RST clear */
static void test_ecr(void)
{
    Pipes p;
    uint8_t buf[8];

    pipes_open(&p, "");
    uart_up(p.qts, true);
    wb(p.qts, ECR, 0x08);           /* transmitter off */
    wb(p.qts, THR, '1');
    wb(p.qts, THR, '2');
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 2);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    wb(p.qts, ECR, 0x08 | 0x04);    /* TX_RST: the FIFO is cleared */
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(p.qts, ECR), ==, 0x08);
    wb(p.qts, THR, '3');
    wb(p.qts, ECR, 0x18);           /* on again: '3' goes */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    g_assert_cmphex(buf[0], ==, '3');
    wb(p.qts, ECR, 0x10);           /* receiver off */
    feed(&p, "rs", 2);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    wb(p.qts, ECR, 0x18);
    g_assert_cmpuint(settle(&p, 2), ==, 2);
    wb(p.qts, ECR, 0x18 | 0x02);    /* RX_RST */
    g_assert_cmpuint(rb(p.qts, RXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(p.qts, LSR) & 1, ==, 0);
    pipes_close(&p);
}

/*
 * The RX timeout after one byte below the trigger, in ns of virtual time:
 * steps of @step until IIR says 0xCC.
 */
static uint64_t timeout_ns(Pipes *p, uint64_t step)
{
    uint64_t t = 0;

    feed(p, "t", 1);
    g_assert_cmpuint(settle(p, 1), ==, 1);
    while ((rb(p->qts, IIR) & 0x3f) != 0x0c && t < 200 * 1000 * 1000) {
        qtest_clock_step(p->qts, step);
        t += step;
    }
    rb(p->qts, RHR);
    return t;
}

/*
 * TRM 12.1.6.3.8.1.3.7.1: the timeout is four times the programmed word
 * length plus 12 bits, or a number of baud clocks set by software.
 * 115200 baud from 48 MHz
 * at 16x with divisor 26 is 8.667 us per bit: 8N1 gives 44 bits, 381 us.
 */
static void test_rx_timeout(void)
{
    Pipes p;
    uint64_t t;

    pipes_open(&p, "");
    uart_up(p.qts, true);
    wb(p.qts, IER, 0x05);
    t = timeout_ns(&p, 10 * 1000);
    g_assert_cmpuint(t, >=, 380 * 1000);
    g_assert_cmpuint(t, <=, 400 * 1000);
    /* 7 bits: 40 bit times */
    wb(p.qts, LCR, 0x02);
    t = timeout_ns(&p, 10 * 1000);
    g_assert_cmpuint(t, >=, 340 * 1000);
    g_assert_cmpuint(t, <=, 360 * 1000);
    wb(p.qts, LCR, 0x03);
    /* TIMEOUTH:L = 200 baud clocks: 1733 us */
    wb(p.qts, TIMEOUTL, 200);
    t = timeout_ns(&p, 10 * 1000);
    g_assert_cmpuint(t, >=, 1730 * 1000);
    g_assert_cmpuint(t, <=, 1750 * 1000);
    wb(p.qts, TIMEOUTL, 0);
    /* 13x: 13/16 of the bit time, 310 us */
    wb(p.qts, MDR1, 3);
    t = timeout_ns(&p, 10 * 1000);
    g_assert_cmpuint(t, >=, 300 * 1000);
    g_assert_cmpuint(t, <=, 320 * 1000);
    /* MDR3[1] NONDEFAULT_FREQ with FREQ_SEL = 8: half of 16x, 190 us */
    wb(p.qts, MDR1, 0);
    wb(p.qts, FREQ_SEL, 8);
    wb(p.qts, MDR3, 0x02);
    t = timeout_ns(&p, 10 * 1000);
    g_assert_cmpuint(t, >=, 180 * 1000);
    g_assert_cmpuint(t, <=, 200 * 1000);
    pipes_close(&p);
}

/* MDR1 = 2: AT ... <CR> and A/ stored, the rest not; UASR set */
static void test_autobaud(void)
{
    Pipes p;
    char got[32];

    pipes_open(&p, "");
    uart_up(p.qts, true);
    wb(p.qts, MDR1, 2);
    wb(p.qts, LCR, 0x80);
    g_assert_cmphex(rb(p.qts, UASR), ==, 0);
    wb(p.qts, LCR, 0x03);
    feed(&p, "xxAxATd1\rzzaTa/q", 16);
    g_assert_cmpuint(settle(&p, 7), ==, 7);
    read_fifo(&p, got, 7);
    g_assert_cmpstr(got, ==, "ATd1\ra/");
    wb(p.qts, LCR, 0x80);
    g_assert_cmphex(rb(p.qts, UASR), ==, 0x21);    /* 8 bits, 115200 */
    wb(p.qts, LCR, 0x03);
    /* MDR1 = 7 resets the detection */
    wb(p.qts, MDR1, 7);
    wb(p.qts, MDR1, 2);
    wb(p.qts, LCR, 0x80);
    g_assert_cmphex(rb(p.qts, UASR), ==, 0);
    wb(p.qts, LCR, 0x03);
    pipes_close(&p);
}

/*
 * EFR[1:0] = 3: XOFF1 then XOFF2 stops the transmitter, XON1 then XON2
 * starts it, neither stored; an XOFF1 not followed by XOFF2 is stored
 * with the next byte (12.1.6.3.8.1.3.3.1). XOFF sets IIR 0x10 (IER[5]).
 */
static void test_seq_flow(void)
{
    Pipes p;
    uint8_t buf[8];
    char got[8];

    pipes_open(&p, "");
    uart_up(p.qts, true);
    conf_b(p.qts, 0x13, 'N', 'n', 'F', 'f');
    wb(p.qts, IER, 0x20);           /* XOFF_IT */
    feed(&p, "Ff", 2);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x10);
    wb(p.qts, THR, 'h');
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 1);
    feed(&p, "Nn", 2);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    g_assert_cmphex(buf[0], ==, 'h');
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    /* F then x: both stored; N then N then n: one N stored */
    feed(&p, "FxNNn", 5);
    g_assert_cmpuint(settle(&p, 3), ==, 3);
    read_fifo(&p, got, 3);
    g_assert_cmpstr(got, ==, "FxN");
    pipes_close(&p);
}

/*
 * EFR[5] special character: a byte equal to XOFF2 is stored and sets IIR
 * 0x10, cleared by the IIR read; EFR[1:0] = 2 XOFF1 also gives 0x10, kept
 * until XON1.
 */
static void test_special_char(void)
{
    Pipes p;

    pipes_open(&p, "");
    uart_up(p.qts, true);
    conf_b(p.qts, 0x30, 0, 0, 0, '#');
    wb(p.qts, IER, 0x20);
    feed(&p, "a#", 2);
    g_assert_cmpuint(settle(&p, 2), ==, 2);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x10);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'a');
    g_assert_cmphex(rb(p.qts, RHR), ==, '#');
    conf_b(p.qts, 0x12, 0x11, 0, 0x13, 0);
    feed(&p, "\x13", 1);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x10);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x10);  /* kept */
    feed(&p, "\x11", 1);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    pipes_close(&p);
}

static void set_cts(QTestState *qts, bool on)
{
    qobject_unref(qtest_qmp(qts, "{'execute': 'qom-set', 'arguments': "
                            "{'path': '" UART8_PATH "', 'property': 'cts', "
                            "'value': %i}}", on));
}

/* IER[7:6]: CTS* or RTS* going inactive raise IIR 0x20, read clears */
static void test_modem_irq(void)
{
    Pipes p;

    pipes_open(&p, "");
    uart_up(p.qts, true);
    set_cts(p.qts, true);           /* as the EVM drives it already */
    wb(p.qts, IER, 0xc0);
    set_cts(p.qts, false);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x20);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    set_cts(p.qts, true);           /* active again: no interrupt */
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    wb(p.qts, MCR, 0x02);           /* RTS* active */
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    wb(p.qts, MCR, 0x00);           /* inactive */
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x20);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    /* priority 6 is below the THR interrupt (3) */
    wb(p.qts, MCR, 0x02);
    wb(p.qts, IER, 0xc2);
    wb(p.qts, MCR, 0x00);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x02);
    wb(p.qts, IER, 0xc0);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x20);
    pipes_close(&p);
}

/*
 * SCR[4]: a falling edge on RX (a start bit) or CTS* sets SSR[1] and the
 * interrupt line, IIR unchanged; only SCR[4] = 0 clears it.
 */
static void test_wakeup(void)
{
    Pipes p;

    pipes_open(&p, "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "sysbus-irq");
    uart_up(p.qts, true);
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, SCR, 0x10);
    feed(&p, "w", 1);
    g_assert_cmpuint(settle(&p, 1), ==, 1);
    g_assert_cmphex(rb(p.qts, SSR) & 0x02, ==, 0x02);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    rb(p.qts, RHR);
    g_assert_cmphex(rb(p.qts, SSR) & 0x02, ==, 0x02);
    wb(p.qts, SCR, 0x00);
    g_assert_cmphex(rb(p.qts, SSR) & 0x02, ==, 0);
    g_assert_false(qtest_get_irq(p.qts, 0));
    /* CTS* falling (CTS becoming active) */
    set_cts(p.qts, false);
    wb(p.qts, SCR, 0x10);
    set_cts(p.qts, true);
    g_assert_cmphex(rb(p.qts, SSR) & 0x02, ==, 0x02);
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, SCR, 0x00);
    pipes_close(&p);
}

/* IER2/ISR2 FIFO-empty interrupts on the line; IER2[2] RHR_IT_DIS */
static void test_ier2(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "sysbus-irq");
    uart_up(p.qts, true);
    g_assert_cmphex(rb(p.qts, ISR2), ==, 0x03);
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, IER2, 0x02);          /* EN_TXFIFO_EMPTY */
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, ISR2, 0x02);
    g_assert_cmphex(rb(p.qts, ISR2), ==, 0x01);
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, THR, 'e');            /* sent at once: empty again */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    g_assert_cmphex(rb(p.qts, ISR2) & 0x02, ==, 0x02);
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, IER2, 0x00);
    g_assert_false(qtest_get_irq(p.qts, 0));
    /* RX FIFO empty after the last byte is read */
    wb(p.qts, ISR2, 0x03);
    wb(p.qts, IER2, 0x01);
    feed(&p, "r", 1);
    g_assert_cmpuint(settle(&p, 1), ==, 1);
    g_assert_false(qtest_get_irq(p.qts, 0));
    rb(p.qts, RHR);
    g_assert_cmphex(rb(p.qts, ISR2), ==, 0x01);
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, ISR2, 0x01);
    wb(p.qts, IER2, 0x00);
    /* RHR_IT_DIS: the RHR interrupt is masked, the timeout is not */
    wb(p.qts, FCR, 0x00);           /* FIFO off: RHR on each byte */
    wb(p.qts, IER, 0x01);
    wb(p.qts, IER2, 0x04);
    feed(&p, "s", 1);
    g_assert_cmphex(wait_lsr(&p, 0x01) & 1, ==, 1);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    wb(p.qts, IER2, 0x00);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x04);
    pipes_close(&p);
}

/*
 * DMA requests: FCR[3] (SCR[0] = 0) mode 1, REQ[0] TX and REQ[1] RX;
 * SCR[2:1] modes 2 (REQ[0] RX) and 3 (REQ[0] TX). RX: asserted at the
 * trigger, dropped after that many reads. TX: asserted below the
 * threshold, dropped after the TX trigger's number of writes.
 */
static void test_dma(void)
{
    Pipes p;
    uint8_t buf[80];

    pipes_open(&p, "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "dma-req");
    uart_up(p.qts, false);
    g_assert_false(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    /* RX trigger 8 (FCR[7:6] = 0), TX trigger 8 spaces; mode 1 */
    wb(p.qts, FCR, 0x09);
    g_assert_true(qtest_get_irq(p.qts, 0));    /* TX FIFO empty */
    g_assert_false(qtest_get_irq(p.qts, 1));
    feed(&p, "0123456", 7);
    g_assert_cmpuint(settle(&p, 7), ==, 7);
    g_assert_false(qtest_get_irq(p.qts, 1));
    feed(&p, "7", 1);
    g_assert_cmpuint(settle(&p, 8), ==, 8);
    g_assert_true(qtest_get_irq(p.qts, 1));
    for (int i = 0; i < 7; i++) {
        rb(p.qts, RHR);
        g_assert_true(qtest_get_irq(p.qts, 1));
    }
    rb(p.qts, RHR);
    g_assert_false(qtest_get_irq(p.qts, 1));
    /* TX: with the transmitter off, 8 writes drop the request, and it is
     * up again only while the FIFO is below 64 - 8 = 56 */
    wb(p.qts, ECR, 0x08);
    for (int i = 0; i < 8; i++) {
        g_assert_true(qtest_get_irq(p.qts, 0));
        wb(p.qts, THR, 'a' + i);
    }
    g_assert_true(qtest_get_irq(p.qts, 0));    /* 8 < 56: again */
    for (int i = 8; i < 56; i++) {
        wb(p.qts, THR, 'a');
    }
    g_assert_false(qtest_get_irq(p.qts, 0));   /* 56 in the FIFO */
    /* MDR3[2] with TX_DMA_THRESHOLD 3: up only below 3 */
    wb(p.qts, MDR3, 0x04);
    wb(p.qts, TX_DMA_THRESHOLD, 3);
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, ECR, 0x18);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 56), ==, 56);
    g_assert_true(qtest_get_irq(p.qts, 0));
    /* SCR modes: 3 = TX on REQ[0], 2 = RX on REQ[0], 0 = none */
    wb(p.qts, SCR, 0x01);           /* mode 0, FCR[3] ignored */
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, SCR, 0x07);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    wb(p.qts, SCR, 0x05);
    g_assert_false(qtest_get_irq(p.qts, 0));
    feed(&p, "01234567", 8);
    g_assert_cmpuint(settle(&p, 8), ==, 8);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    pipes_close(&p);
}

/*
 * The line: LCR[1:0] 5-8 data bits (upper bits not sent, read as 0),
 * EFR2[0] MSB first; EFR2[1] RHR overrun with the FIFO off.
 */
static void test_line(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "");
    uart_up(p.qts, false);
    wb(p.qts, LCR, 0x02);           /* 7 bits */
    wb(p.qts, THR, 0xff);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    g_assert_cmphex(buf[0], ==, 0x7f);
    feed(&p, "\xe1", 1);
    g_assert_cmphex(wait_lsr(&p, 0x01) & 1, ==, 1);
    g_assert_cmphex(rb(p.qts, RHR), ==, 0x61);
    wb(p.qts, LCR, 0x03);
    wb(p.qts, EFR2, 0x01);          /* MSB first */
    wb(p.qts, THR, 0x01);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    g_assert_cmphex(buf[0], ==, 0x80);
    feed(&p, "\x03", 1);
    g_assert_cmphex(wait_lsr(&p, 0x01) & 1, ==, 1);
    g_assert_cmphex(rb(p.qts, RHR), ==, 0xc0);
    wb(p.qts, EFR2, 0x02);          /* RHR overrun, FIFO off */
    feed(&p, "uv", 2);
    g_assert_cmphex(wait_lsr(&p, 0x03) & 0x03, ==, 0x03);  /* DR, OE */
    g_assert_cmphex(rb(p.qts, RHR), ==, 'v');
    pipes_close(&p);
}

/* MDR3[4:3]: RTS* is the RS-485 direction while the transmitter works */
static void test_rs485(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "rts-n");
    uart_up(p.qts, true);
    wb(p.qts, MCR, 0x02);           /* RTS* active: low */
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, MCR, 0x00);
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, MDR3, 0x10);          /* DIR_EN, DIR_POL 0: RX high */
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, ECR, 0x08);           /* hold the byte: transmitting */
    wb(p.qts, THR, 'd');
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, ECR, 0x18);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 1), ==, 1);
    qtest_clock_step(p.qts, 30000); /* 3-bit guard band, 12.1.6.3.8.2.1 */
    g_assert_true(qtest_get_irq(p.qts, 0));
    wb(p.qts, MDR3, 0x18);          /* DIR_POL 1: RX low */
    g_assert_false(qtest_get_irq(p.qts, 0));
    pipes_close(&p);
}

/* MDR1 = 1, 4, 5, 6: the IR stub; LSR/IIR show the IrDA/CIR views */
static void test_ir_stub(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "");
    uart_up(p.qts, true);
    wb(p.qts, MDR1, 1);             /* SIR */
    g_assert_cmphex(rb(p.qts, LSR), ==, 0x83);
    wb(p.qts, IER, 0x02);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0x02);
    wb(p.qts, THR, 'i');
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 0);
    feed(&p, "z", 1);
    g_assert_cmpuint(settle(&p, 0), ==, 0);
    wb(p.qts, MDR1, 6);             /* CIR */
    g_assert_cmphex(rb(p.qts, LSR), ==, 0x81);
    wb(p.qts, MDR1, 0);
    g_assert_cmpuint(settle(&p, 1), ==, 1);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'z');
    pipes_close(&p);
}

/*
 * FCR[5:4] TX_FIFO_TRIG needs EFR[4]. The THR interrupt (SCR[3] = 0)
 * stays while the TX FIFO has at least the trigger's spaces free.
 */
static void test_fcr_tx_trig(void)
{
    Pipes p;

    pipes_open(&p, "");
    uart_up(p.qts, true);
    wb(p.qts, ECR, 0x08);           /* keep what is written */
    wb(p.qts, IER, 0x02);
    wb(p.qts, FCR, 0x31);           /* 56 spaces */
    for (int i = 0; i < 9; i++) {
        wb(p.qts, THR, 'q');
    }
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);  /* 55 free */
    /* without EFR[4] the write keeps the old FCR[5:4] (3) */
    wb(p.qts, LCR, 0xbf);
    wb(p.qts, EFR, 0x00);
    wb(p.qts, LCR, 0x03);
    wb(p.qts, FCR, 0x07);           /* would be 8 spaces with EFR[4] */
    for (int i = 0; i < 9; i++) {
        wb(p.qts, THR, 'q');
    }
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    wb(p.qts, LCR, 0xbf);
    wb(p.qts, EFR, 0x10);
    wb(p.qts, LCR, 0x03);
    wb(p.qts, FCR, 0x07);           /* now 8 spaces */
    for (int i = 0; i < 9; i++) {
        wb(p.qts, THR, 'q');
    }
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x02);
    pipes_close(&p);
}

/* What the transmitter has put on the line by now (no clock step) */
static size_t out_now(Pipes *p, uint8_t *buf, size_t max)
{
    ssize_t r;

    rb(p->qts, IER);                /* a turn of the main loop */
    r = read(p->out, buf, max);
    return r > 0 ? r : 0;
}

/*
 * The transmitter's pace (TRM 12.1.6.3.8.1.1, Table 12-86): 115200 baud is
 * 8.667 us per bit, an 8N1 character 86.67 us. LSR[6] TX_SR_E stays 0 and
 * the character is not on the line until then; SCR[3] holds the THR
 * interrupt back as long; TIMEGUARD adds idle bit times after each
 * character (sheet 243_UART0 UART_TIMEGUARD).
 */
static void test_tx_pacing(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "");
    uart_up(p.qts, true);
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x60);
    wb(p.qts, THR, 'x');
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x20);  /* FIFO empty only */
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 0);
    qtest_clock_step(p.qts, 80000);
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x20);
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 0);
    qtest_clock_step(p.qts, 10000);
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x60);
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 1);
    g_assert_cmphex(buf[0], ==, 'x');

    /* SCR[3]: the THR interrupt waits for the shift register */
    wb(p.qts, SCR, 0x08);
    wb(p.qts, IER, 0x02);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x02);
    wb(p.qts, THR, 'y');
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    qtest_clock_step(p.qts, 80000);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    qtest_clock_step(p.qts, 10000);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x02);
    /* SCR[3] = 0, FIFO on: at the TX trigger, with the character under way */
    wb(p.qts, SCR, 0x00);
    wb(p.qts, THR, 'z');
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x02);
    wb(p.qts, IER, 0x00);
    qtest_clock_step(p.qts, 90000);
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 2);

    /* TIMEGUARD = 10 bit times: 86.67 us of idle line after a character */
    wb(p.qts, TIMEGUARD, 10);
    g_assert_cmphex(rb(p.qts, TIMEGUARD), ==, 10);
    wb(p.qts, THR, '1');
    wb(p.qts, THR, '2');
    qtest_clock_step(p.qts, 90000);         /* 90 us: '1' is out */
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 1);
    g_assert_cmphex(buf[0], ==, '1');
    qtest_clock_step(p.qts, 160000);        /* 250 us: '2' not yet (260) */
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 0);
    qtest_clock_step(p.qts, 20000);         /* 270 us */
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 1);
    g_assert_cmphex(buf[0], ==, '2');
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x20);  /* its guard time */
    qtest_clock_step(p.qts, 80000);         /* 350 us: past 346.7 */
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x60);
    pipes_close(&p);
}

/* "tx-pacing=off": the transmitter sends at once, TIMEGUARD is only kept */
static void test_tx_pacing_off(void)
{
    Pipes p;
    uint8_t buf[4];

    pipes_open(&p, "-global ti-am64-uart.tx-pacing=off");
    uart_up(p.qts, true);
    wb(p.qts, TIMEGUARD, 200);
    wb(p.qts, THR, 'a');
    wb(p.qts, THR, 'b');
    g_assert_cmphex(rb(p.qts, LSR) & 0x60, ==, 0x60);
    g_assert_cmpuint(out_now(&p, buf, sizeof(buf)), ==, 2);
    g_assert_cmphex(rb(p.qts, TIMEGUARD), ==, 200);
    pipes_close(&p);
}

static void set_in(QTestState *qts, const char *name, bool on)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-set', 'arguments': "
                         "{'path': %s, 'property': %s, 'value': %i}}",
                         B == B8 ? UART8_PATH : UART0_PATH, name, on);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * The modem inputs (sheet 243_UART0 UART_MSR): reset 0h; MSR[7:4] follow
 * CTS*, DSR*, RI*, DCD*, MSR[3:0] say which changed (RI only when it goes
 * inactive) and clear on the read; the modem status interrupt (IER[3],
 * Table 12-72: reset by the MSR read); MCR[3:0] in loopback; the DSR
 * interrupt (SCR[5]). TRM 5.5.33.1: full modem handshaking only on MAIN
 * UART0, so this runs on main_uart0; main_uart8's DSR*, DCD*, RI* move
 * nothing (/j784s4-misc-blocks-behav/uart-modem-mcu-wkup).
 */
static void test_modem_inputs(void)
{
    Pipes p;

    pipes_open(&p, "");
    B = 0x02800000ULL;                      /* main_uart0 */
    qtest_irq_intercept_out_named(p.qts, UART0_PATH, "sysbus-irq");
    uart_up(p.qts, false);
    set_in(p.qts, "cts", true);             /* CTS* active, as on uart8 */
    rb(p.qts, MSR);                         /* clear the change bit */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x10);
    set_in(p.qts, "cts", false);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x01);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x00);
    set_in(p.qts, "cts", true);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x11);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x10);
    set_in(p.qts, "dsr", true);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x32);
    set_in(p.qts, "ri", true);              /* RI* falling: no RI_STS */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x70);
    set_in(p.qts, "ri", false);             /* low to high */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x34);
    set_in(p.qts, "dcd", true);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0xb8);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0xb0);

    wb(p.qts, IER, 0x08);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    g_assert_false(qtest_get_irq(p.qts, 0));
    set_in(p.qts, "cts", false);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x00);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x00);  /* not by IIR */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0xa1);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    g_assert_false(qtest_get_irq(p.qts, 0));
    wb(p.qts, IER, 0x00);

    /* Loopback: the inputs are MCR[1], [0], [2], [3] */
    wb(p.qts, MCR, 0x10);                   /* DSR, DCD go inactive */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x0a);
    wb(p.qts, MCR, 0x1f);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0xfb);
    wb(p.qts, MCR, 0x10);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x0f);
    g_assert_cmphex(rb(p.qts, MSR), ==, 0x00);
    wb(p.qts, MCR, 0x00);                   /* the pins again */
    g_assert_cmphex(rb(p.qts, MSR), ==, 0xaa);

    /* SCR[5]: DSR* going inactive, IIR 0x20, cleared by the IIR read */
    wb(p.qts, SCR, 0x20);
    set_in(p.qts, "dsr", false);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x20);
    g_assert_cmphex(rb(p.qts, IIR) & 0x3f, ==, 0x01);
    g_assert_false(qtest_get_irq(p.qts, 0));
    B = B8;
    pipes_close(&p);
}

/*
 * "rx-overrun=on": the far end sends at the line speed and doesn't wait.
 * TRM 12.1.6.3.8.1.3.6 and 12.1.6.3.6: a character that finds the RX FIFO
 * full sets LSR[1] RX_OE and is lost, the FIFO is not overwritten; with
 * the FIFO off RHR keeps the first character unless EFR2[1]. A character
 * that comes with the receiver off (ECR RX_EN = 0) is lost.
 */
static void test_rx_overrun(void)
{
    Pipes p;
    char buf[66];

    pipes_open(&p, "-global ti-am64-uart.rx-overrun=on");
    uart_up(p.qts, true);
    for (unsigned i = 0; i < 66; i++) {
        buf[i] = i + 1;
    }
    feed(&p, buf, 65);
    g_assert_cmpuint(settle(&p, 64), ==, 64);
    g_assert_cmphex(wait_lsr(&p, 0x02) & 0x03, ==, 0x03);
    /*
     * The 66th by itself, once the 65th is seen lost: its overrun sets
     * RX_OE again, which says it has come (a fixed sleep did not, on a
     * loaded host, and it then came after the FIFO was read out).
     */
    feed(&p, buf + 65, 1);
    g_assert_cmphex(wait_lsr(&p, 0x02) & 0x03, ==, 0x03);
    g_assert_cmphex(rb(p.qts, LSR) & 0x02, ==, 0);     /* cleared by read */
    for (unsigned i = 0; i < 64; i++) {
        g_assert_cmphex(rb(p.qts, RHR), ==, i + 1);
    }
    g_usleep(50 * 1000);
    g_assert_cmphex(rb(p.qts, LSR) & 0x01, ==, 0);     /* 65, 66 are lost */
    feed(&p, "n", 1);                       /* reception goes on */
    g_assert_cmpuint(settle(&p, 1), ==, 1);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'n');

    wb(p.qts, FCR, 0x00);                   /* FIFO off: RHR is kept */
    feed(&p, "AB", 2);
    g_assert_cmphex(wait_lsr(&p, 0x03) & 0x03, ==, 0x03);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'A');
    g_usleep(50 * 1000);
    g_assert_cmphex(rb(p.qts, LSR) & 0x01, ==, 0);
    wb(p.qts, EFR2, 0x02);                  /* RHR_OVERRUN: overwritten */
    feed(&p, "CD", 2);
    g_assert_cmphex(wait_lsr(&p, 0x03) & 0x03, ==, 0x03);
    g_assert_cmphex(rb(p.qts, RHR), ==, 'D');
    wb(p.qts, EFR2, 0x00);

    wb(p.qts, ECR, 0x10);                   /* receiver off */
    feed(&p, "z", 1);
    g_usleep(50 * 1000);
    wb(p.qts, ECR, 0x18);
    g_usleep(50 * 1000);
    g_assert_cmphex(rb(p.qts, LSR) & 0x01, ==, 0);
    pipes_close(&p);
}

/*
 * A transfer in MCR[4] loopback read as TI Linux 8250_omap.c reads it
 * (as TI's serialcheck in loopback): FIFO on, RX trigger 48 from TLR with
 * SCR[7] (RX_TRIGGER, TRIGGER_TLR_MASK), TX trigger 1, SCR[3] TX_EMPTY
 * (priv->scr), IER = RDI | THRI | RLSI; each interrupt reads IIR, LSR,
 * then RHR while LSR[0] (serial8250_rx_chars) and fills the TX FIFO with
 * up to 64 bytes once THR is empty (serial8250_tx_chars), turning THRI
 * off with the last of them (__stop_tx()). The tail below the trigger
 * then comes by the RX timeout (IIR 0x0C) alone. Every byte must come
 * back in order, with no LSR[1] overrun, and none on the line (sheet
 * 243_UART0 UART_MCR[4] LOOPBACK_EN: "The transmit output is looped back
 * to the receive input internally").
 */
typedef struct LoopRate {
    unsigned baud;
    uint16_t div;
    uint8_t mdr1;               /* 0 = 16x, 3 = 13x */
    unsigned n;                 /* not a multiple of 48 */
} LoopRate;

static const LoopRate loop_rates[] = {
    { 9600, 313, 0, 4801 },     /* 48 MHz / 16 / 313 = 9585 */
    { 115200, 26, 0, 5007 },
    { 921600, 4, 3, 3001 },     /* 48 MHz / 13 / 4 = 923077 */
    { 1000000, 3, 0, 3001 },
    { 3000000, 1, 0, 2999 },
};

static void omap8250_loop_up(QTestState *qts, const LoopRate *r)
{
    wb(qts, MDR1, 7);
    wb(qts, LCR, 0xbf);
    wb(qts, EFR, 0x10);             /* ENHANCED_EN */
    wb(qts, LCR, 0x80);
    wb(qts, DLL, r->div & 0xff);
    wb(qts, DLH, r->div >> 8);
    wb(qts, LCR, 0x03);
    wb(qts, MCR, 0x40);             /* TCR_TLR */
    wb(qts, FCR, 0x17);             /* FIFO on, cleared, TX trigger bits 1 */
    wb(qts, TLR, 12 << 4);          /* RX 48, TX from FCR (1 with SCR[6]) */
    wb(qts, MCR, 0x1b);             /* loopback, DTR, RTS, OUT2 */
    wb(qts, SCR, 0xc8);
    wb(qts, MDR1, r->mdr1);
    wb(qts, IER, 0x07);
}

static void loop_transfer(const LoopRate *r)
{
    Pipes p;
    g_autofree uint8_t *tx = g_malloc(r->n);
    g_autofree uint8_t *rx = g_malloc0(r->n);
    uint64_t char_ns = 10ULL * 1000000000ULL / r->baud;
    uint64_t step = MAX(char_ns / 2, 500), t = 0;
    uint64_t limit = r->n * char_ns * 3 + 10000000;
    size_t sent = 0, got = 0, extra = 0, line = 0;
    unsigned oe = 0, timeouts = 0;
    uint8_t buf[256];

    for (unsigned i = 0; i < r->n; i++) {
        tx[i] = (i * 37 + (i >> 8)) & 0xff;
    }
    pipes_open(&p, "");
    omap8250_loop_up(p.qts, r);
    while (got < r->n && t < limit) {
        uint8_t iir = rb(p.qts, IIR), lsr;
        bool busy = false;

        if (!(iir & 0x01)) {
            if ((iir & 0x3e) == 0x0c) {
                timeouts++;
            }
            lsr = rb(p.qts, LSR);
            while (lsr & 0x03) {
                oe += !!(lsr & 0x02);
                if (!(lsr & 0x01)) {
                    break;
                }
                if (got < r->n) {
                    rx[got++] = rb(p.qts, RHR);
                } else {
                    rb(p.qts, RHR);
                    extra++;
                }
                busy = true;
                lsr = rb(p.qts, LSR);
            }
            if ((lsr & 0x20) && sent < r->n) {
                for (unsigned k = 0; k < 64 && sent < r->n; k++) {
                    wb(p.qts, THR, tx[sent++]);
                }
                if (sent == r->n) {
                    /* the buffer is empty: __stop_tx(), THRI off */
                    wb(p.qts, IER, 0x05);
                }
                busy = true;
            }
        }
        if (!busy) {
            qtest_clock_step(p.qts, step);
            t += step;
        }
    }
    line = out_now(&p, buf, sizeof(buf));
    g_test_message("%u baud: sent %zu, received %zu of %u, %u RX timeouts, "
                   "%u overruns, %zu extra, %zu on the line, %" PRIu64
                   " us", r->baud, sent, got, r->n, timeouts, oe, extra,
                   line, t / 1000);
    g_assert_cmpuint(sent, ==, r->n);
    g_assert_cmpuint(got, ==, r->n);
    g_assert_cmpuint(oe, ==, 0);
    g_assert_cmpuint(extra, ==, 0);
    g_assert_cmpuint(line, ==, 0);
    g_assert_cmpuint(timeouts, >=, 1);
    g_assert(memcmp(tx, rx, r->n) == 0);
    pipes_close(&p);
}

static void test_loop_transfer(const void *opaque)
{
    loop_transfer(opaque);
}

/*
 * L2 part B: TI's serialcheck -m d (one duplex process) in MCR[4] loopback
 * lost one character, silently, at 115200 baud and up, always the last of
 * one of 8250_omap's 64-byte TX loads. A vCPU serves each interrupt some
 * time after it rises; when the RX trigger (48) interrupt comes about 17
 * character times late, the guest finds the TX FIFO just empty (LSR[5],
 * the last character still in the shift register), reads the RX FIFO and
 * loads 64 more: 65 characters are on their way to a 64-byte RX FIFO, and
 * the next late RX interrupt finds it full at the 65th (the trace event
 * serial_rx_overrun said "RX level 64"). omap8250_irq() reads LSR before
 * serial8250_handle_irq(), so the OE never reaches icount.
 *
 * A fixed lateness never does it: to find LSR[5] set with the shift
 * register busy the guest must come 15 to 16 character times after the RX
 * trigger, and the next trigger leaves it 17. A vCPU's lateness varies;
 * here it serves the UART's interrupt alternately 15.5 and 18 character
 * times after it rose (a timing model of the loop showed the loss with
 * that), as 8250_omap does: LSR, IIR, LSR, RHR while LSR[0], then
 * 64 TX bytes if LSR[5]. By default the loopback waits for room in the RX
 * FIFO (ti_uart_loop_full()), and every byte comes back; with the property
 * rx-overrun=on it overruns as a wire would, which shows the loss.
 */
static void loop_late_run(bool wire, unsigned *lost, unsigned *oe_out)
{
    const unsigned n = 3001, baud = 115200;
    Pipes p;
    g_autofree uint8_t *tx = g_malloc(n);
    g_autofree uint8_t *rx = g_malloc0(n);
    uint64_t char_ns = 10ULL * 1000000000ULL / baud;
    const uint64_t late[2] = { char_ns * 31 / 2, char_ns * 18 };
    uint64_t step = char_ns / 8, t = 0;
    uint64_t limit = n * char_ns * 4 + 10000000;
    int64_t since = -1;
    uint64_t served = 0;
    size_t sent = 0, got = 0;
    unsigned oe = 0, irqs = 0;
    static const LoopRate r = { 115200, 26, 0, 3001 };

    for (unsigned i = 0; i < n; i++) {
        tx[i] = (i * 37 + (i >> 8)) & 0xff;
    }
    pipes_open(&p, wire ? "-global ti-am64-uart.rx-overrun=on" : "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "sysbus-irq");
    omap8250_loop_up(p.qts, &r);
    while (got < n && t < limit) {
        if (qtest_get_irq(p.qts, 0)) {
            if (since < 0) {
                since = t;
            }
            if (t - since >= late[irqs % 2]) {
                uint8_t lsr;

                since = -1;
                served = t;
                irqs++;
                oe += !!(rb(p.qts, LSR) & 0x02);    /* omap8250_irq() */
                rb(p.qts, IIR);
                lsr = rb(p.qts, LSR);               /* handle_irq() */
                while (lsr & 0x03) {
                    oe += !!(lsr & 0x02);
                    if (!(lsr & 0x01)) {
                        break;
                    }
                    if (got < n) {
                        rx[got++] = rb(p.qts, RHR);
                    } else {
                        rb(p.qts, RHR);
                    }
                    lsr = rb(p.qts, LSR);
                }
                if ((lsr & 0x20) && sent < n) {
                    for (unsigned k = 0; k < 64 && sent < n; k++) {
                        wb(p.qts, THR, tx[sent++]);
                    }
                    if (sent == n) {
                        wb(p.qts, IER, 0x05);       /* __stop_tx() */
                    }
                }
                continue;
            }
        } else {
            since = -1;
            if (sent == n && t - served > 200 * char_ns) {
                break;              /* all sent, the line idle: the rest lost */
            }
        }
        qtest_clock_step(p.qts, step);
        t += step;
    }
    *lost = 0;
    for (size_t i = 0, j = 0; i < n; i++) {
        /* count the sent bytes missing from what came back, in order */
        if (j < got && rx[j] == tx[i]) {
            j++;
        } else {
            (*lost)++;
        }
    }
    *oe_out = oe;
    g_test_message("%s, served 15.5/18 chars late: sent %zu, received %zu "
                   "of %u, %u lost, %u OE seen, %u interrupts, %" PRIu64 " us",
                   wire ? "rx-overrun=on" : "default", sent, got,
                   n, *lost, oe, irqs, t / 1000);
    if (!wire) {
        g_assert_cmpuint(sent, ==, n);
        g_assert_cmpuint(got, ==, n);
        g_assert(memcmp(tx, rx, n) == 0);
    }
    pipes_close(&p);
}

static void test_loop_late(void)
{
    unsigned lost, oe;

    loop_late_run(false, &lost, &oe);
    g_assert_cmpuint(lost, ==, 0);
    g_assert_cmpuint(oe, ==, 0);
    /* the wire overruns: the case reproduces what the guest saw */
    loop_late_run(true, &lost, &oe);
    g_assert_cmpuint(lost, >=, 1);
}

/*
 * DMA request edges (12.1.6.3.6.4.2): a request "is deasserted when the
 * number of bytes defined by the threshold level is read" (RX) or the TX
 * trigger's spaces "written", and "is again asserted" on the next compare.
 * An edge-triggered DMA event (a PDMA X-Y channel) sees one rising edge
 * per burst, so the line falls between bursts, even when the next compare
 * asserts it at once. FIFO off: one request, one edge, per character.
 */
static void test_dma_edges(void)
{
    Pipes p;
    uint8_t buf[80];
    unsigned bursts;

    pipes_open(&p, "");
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "dma-req");
    uart_up(p.qts, false);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 0);
    /* mode 1: REQ[0] TX, REQ[1] RX; RX trigger 8, TX trigger 8 spaces */
    wb(p.qts, FCR, 0x09);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 1);
    /* TX, transmitter off: 8-byte bursts while REQ[0] is up, to 56 */
    wb(p.qts, ECR, 0x08);
    bursts = 0;
    while (qtest_get_irq(p.qts, 0) && bursts < 20) {
        for (int i = 0; i < 8; i++) {
            wb(p.qts, THR, 'a' + i);
        }
        bursts++;
    }
    g_assert_cmpuint(bursts, ==, 7);                /* 56 = 64 - 8 */
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 56);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 7);
    /* the line drains: up again once below 56 */
    wb(p.qts, ECR, 0x18);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 56), ==, 56);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 8);
    /* RX: 64 bytes, read in 8-byte bursts while REQ[1] is up */
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 0);
    feed(&p, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+-",
         64);
    g_assert_cmpuint(settle(&p, 64), ==, 64);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 1);
    bursts = 0;
    while (qtest_get_irq(p.qts, 1) && bursts < 20) {
        for (int i = 0; i < 8; i++) {
            rb(p.qts, RHR);
        }
        bursts++;
    }
    g_assert_cmpuint(bursts, ==, 8);
    g_assert_cmpuint(rb(p.qts, RXFIFO_LVL), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 8);
    /* FIFO off (FCR[3] still mode 1): one edge per character each way */
    wb(p.qts, FCR, 0x08);
    {
        unsigned tx0 = qtest_get_irq_raises(p.qts, 0);
        unsigned rx0 = qtest_get_irq_raises(p.qts, 1);

        for (int i = 0; i < 4; i++) {
            g_assert_true(qtest_get_irq(p.qts, 0));
            wb(p.qts, THR, 'w' + i);
            g_assert_cmpuint(drain_out(&p, buf, 1, 1), ==, 1);
        }
        g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0) - tx0, ==, 4);
        for (int i = 0; i < 3; i++) {
            gint64 end = g_get_monotonic_time() + WAIT_S * G_USEC_PER_SEC;

            feed(&p, "r", 1);
            while (!(rb(p.qts, LSR) & 0x01) &&
                   g_get_monotonic_time() < end) {
                g_usleep(1000);
            }
            g_assert_true(qtest_get_irq(p.qts, 1));
            g_assert_cmpuint(rb(p.qts, RHR), ==, 'r');
            g_assert_false(qtest_get_irq(p.qts, 1));
        }
        g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1) - rx0, ==, 3);
    }
    pipes_close(&p);
}

/* the times a UART drove a dma-req line (trace ti_uart_dma_req) */
static unsigned dma_driven(const char *log)
{
    g_autofree char *buf = NULL;
    unsigned n = 0;

    if (!g_file_get_contents(log, &buf, NULL, NULL)) {
        return 0;
    }
    for (char *c = buf; (c = strstr(c, "UART_nDMA_REQ[")); c++) {
        n++;
    }
    return n;
}

/* register accesses that change no request: LSR, IER, SCR (no IIR) */
static void dma_idle_accesses(QTestState *qts, uint8_t scr)
{
    for (int i = 0; i < 20; i++) {
        rb(qts, LSR);
        rb(qts, IER);
        wb(qts, IER, 0x00);
        rb(qts, SCR);
        wb(qts, SCR, scr);
    }
}

/*
 * A DMA request line is driven only when its level changes
 * (12.1.6.3.6.4.2: asserted, deasserted once its bytes have moved). An
 * unrelated register access leaves a raised request up without driving
 * it again, each request gives exactly one rising edge, and in DMA mode 0
 * (SCR[0] = 1, SCR[2:1] = 0) the UART leaves both lines alone: a PDMA
 * input that something else holds high stays high. The intercepted line
 * reports changes only, so a set to the level it already has is seen
 * through the trace event ti_uart_dma_req (one line per drive).
 */
static void test_dma_hold(void)
{
    Pipes p;
    g_autofree char *log = NULL, *extra = NULL;
    uint8_t buf[16];
    int fd = g_file_open_tmp("j784s4-uart-dma-XXXXXX.log", &log, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    extra = g_strdup_printf("-d trace:ti_uart_dma_req -D %s", log);
    pipes_open(&p, extra);
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "dma-req");
    uart_up(p.qts, false);

    /* mode 0, FIFO on: the TX request is up inside, on no line */
    wb(p.qts, SCR, 0x01);
    wb(p.qts, FCR, 0x01);
    dma_idle_accesses(p.qts, 0x01);
    wb(p.qts, THR, 'm');
    g_assert_cmpuint(drain_out(&p, buf, 1, 1), ==, 1);
    feed(&p, "n", 1);
    g_assert_cmpuint(settle(&p, 1), ==, 1);
    g_assert_cmpuint(rb(p.qts, RHR), ==, 'n');
    g_assert_false(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 0);
    g_assert_cmpuint(dma_driven(log), ==, 0);

    /* mode 1: REQ[0] TX rises once, and stays up across the accesses */
    wb(p.qts, SCR, 0x03);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 1);
    g_assert_cmpuint(dma_driven(log), ==, 1);
    dma_idle_accesses(p.qts, 0x03);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 1);
    g_assert_cmpuint(dma_driven(log), ==, 1);

    /* transmitter off; each 8-byte burst: one new request, one edge */
    wb(p.qts, ECR, 0x08);
    for (int burst = 1; burst <= 2; burst++) {
        for (int i = 0; i < 8; i++) {
            wb(p.qts, THR, 'a' + i);
        }
        g_assert_true(qtest_get_irq(p.qts, 0));
        g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 1 + burst);
        g_assert_cmpuint(dma_driven(log), ==, 1 + 2 * burst);
        dma_idle_accesses(p.qts, 0x03);
        g_assert_cmpuint(dma_driven(log), ==, 1 + 2 * burst);
    }
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 16);

    /* RX trigger 8: REQ[1] rises once, holds, falls once 8 are read */
    feed(&p, "01234567", 8);
    g_assert_cmpuint(settle(&p, 8), ==, 8);
    g_assert_true(qtest_get_irq(p.qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 1);
    g_assert_cmpuint(dma_driven(log), ==, 6);
    dma_idle_accesses(p.qts, 0x03);
    g_assert_cmpuint(dma_driven(log), ==, 6);
    for (int i = 0; i < 8; i++) {
        g_assert_cmpuint(rb(p.qts, RHR), ==, '0' + i);
    }
    g_assert_false(qtest_get_irq(p.qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 1), ==, 1);
    g_assert_cmpuint(dma_driven(log), ==, 7);

    /* back to mode 0: REQ[0] lowered once, then left alone */
    wb(p.qts, SCR, 0x01);
    g_assert_false(qtest_get_irq(p.qts, 0));
    g_assert_cmpuint(dma_driven(log), ==, 8);
    dma_idle_accesses(p.qts, 0x01);
    for (int i = 0; i < 8; i++) {
        wb(p.qts, THR, 'p' + i);
    }
    g_assert_cmpuint(dma_driven(log), ==, 8);
    g_assert_cmpuint(qtest_get_irq_raises(p.qts, 0), ==, 3);

    /* a soft reset (SYSC[1]) lowers a raised request */
    wb(p.qts, SCR, 0x03);
    g_assert_true(qtest_get_irq(p.qts, 0));
    g_assert_cmpuint(dma_driven(log), ==, 9);
    wb(p.qts, 0x54, 0x02);
    g_assert_false(qtest_get_irq(p.qts, 0));
    g_assert_false(qtest_get_irq(p.qts, 1));
    g_assert_cmpuint(dma_driven(log), ==, 10);
    pipes_close(&p);
    unlink(log);
}

/*
 * The steps TI's serialcheck.sh takes at the end (two serialcheck
 * processes on one port, both with -k): the transmitting one clears
 * TIOCM_LOOP (MCR[4]) as soon as its last write() returns, with bytes
 * still in the TX FIFO. From then on they leave on the TX pin, not into
 * RX (UART_MCR[4] LOOPBACK_EN 0: "Normal operating mode"); none is lost
 * from the sum of the two and no overrun is set.
 */
static void test_loop_clear(void)
{
    static const LoopRate r = { 9600, 313, 0, 20 };
    uint64_t char_ns = 10ULL * 1000000000ULL / r.baud;
    Pipes p;
    uint8_t buf[64];
    unsigned lvl, out = 0, rxn = 0;

    pipes_open(&p, "");
    omap8250_loop_up(p.qts, &r);
    wb(p.qts, IER, 0x00);
    for (unsigned i = 0; i < r.n; i++) {
        wb(p.qts, THR, 'a' + i);
    }
    for (unsigned i = 0; i < 100 && rb(p.qts, RXFIFO_LVL) < 5; i++) {
        qtest_clock_step(p.qts, char_ns / 4);
    }
    lvl = rb(p.qts, RXFIFO_LVL);
    g_assert_cmpuint(lvl, >=, 5);
    g_assert_cmpuint(lvl, <=, 6);
    wb(p.qts, MCR, 0x0b);           /* loopback off, the rest still queued */
    for (unsigned i = 0; i < 4 * r.n; i++) {
        qtest_clock_step(p.qts, char_ns / 2);
        out += out_now(&p, buf + out, sizeof(buf) - out);
    }
    g_assert_cmphex(rb(p.qts, LSR) & 0x63, ==, 0x61);  /* idle, no OE */
    rxn = rb(p.qts, RXFIFO_LVL);
    for (unsigned i = 0; i < rxn; i++) {
        g_assert_cmphex(rb(p.qts, RHR), ==, 'a' + i);
    }
    for (unsigned i = 0; i < out; i++) {
        g_assert_cmphex(buf[i], ==, 'a' + rxn + i);
    }
    g_assert_cmpuint(rxn + out, ==, r.n);
    g_assert_cmpuint(rxn, >=, lvl);
    g_assert_cmpuint(rxn, <=, lvl + 1);
    pipes_close(&p);
}

/*
 * The console's output across a snapshot (stress 2d, migration 2): main_uart8
 * driven as TI Linux 8250_omap.c drives the console, interrupt-driven (FIFO
 * on, TX trigger 1 with SCR[3] TX_EMPTY, SCR 0xC8 as priv->scr, IER = RLSI |
 * RDI | THRI while the buffer has bytes, up to 64 per THR interrupt; THRI off
 * with the last), at 115200 baud with the transmitter paced. With bytes in
 * the TX FIFO and one under way on the line the VM is stopped, then (a) HMP
 * savevm, info snapshots, loadvm, delvm in the same QEMU (loadvm resets the
 * machine before it loads the state), or (b) migrated to a file and loaded
 * by a new QEMU with -incoming; then cont. Every byte must reach the
 * chardev, in order, and the THR interrupt must come on the UART's line
 * (the sysbus IRQ the GIC's SPI 248 takes) each time the FIFO and shift
 * register empty, so that the driver goes on without a printk's polled
 * write to wake it.
 */
typedef enum SnapRoute {
    SNAP_LOADVM,
    SNAP_FILE,
} SnapRoute;

static void omap8250_console_up(QTestState *qts)
{
    wb(qts, MDR1, 7);
    wb(qts, LCR, 0xbf);
    wb(qts, EFR, 0x10);             /* ENHANCED_EN */
    wb(qts, LCR, 0x80);
    wb(qts, DLL, 26);               /* 115200 from 3 MHz */
    wb(qts, DLH, 0);
    wb(qts, LCR, 0x03);
    wb(qts, MCR, 0x40);             /* TCR_TLR */
    wb(qts, FCR, 0x17);             /* FIFO on, cleared, TX trigger bits 1 */
    wb(qts, TLR, 12 << 4);
    wb(qts, MCR, 0x0b);             /* DTR, RTS, OUT2, no loopback */
    wb(qts, SCR, 0xc8);
    wb(qts, MDR1, 0);
    wb(qts, IER, 0x05);             /* RLSI | RDI, THRI when there is output */
}

static char *snap_qcow2(const char *dir)
{
    char *img = g_strdup_printf("%s/snap.qcow2", dir);

    mkqcow2(img, 16);
    return img;
}

static void snap_wait_migration(QTestState *qts)
{
    for (int i = 0; i < 60000; i++) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        const char *st = qdict_haskey(ret, "status") ?
                         qdict_get_str(ret, "status") : "none";
        bool done = !strcmp(st, "completed");

        g_assert_cmpstr(st, !=, "failed");
        qobject_unref(rsp);
        if (done) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

static void snap_hmp(QTestState *qts, const char *cmd)
{
    g_autofree char *out = qtest_hmp(qts, "%s", cmd);

    g_test_message("HMP %s: %s", cmd, out);
    if (!g_str_has_prefix(cmd, "info ")) {
        g_assert_cmpstr(out, ==, "");
    }
}

static void test_snapshot_tx(const void *opaque)
{
    SnapRoute route = GPOINTER_TO_INT(opaque);
    enum { N = 400, SNAP_AT = 150 };
    uint64_t step = 20000, t = 0, limit = 200 * 1000 * 1000;
    g_autofree char *dir = g_dir_make_tmp("j784s4-uart-snap-XXXXXX", NULL);
    g_autofree char *img = snap_qcow2(dir);
    g_autofree char *extra = g_strdup_printf(
        "-drive if=none,id=snap,format=qcow2,file=%s", img);
    g_autofree char *mig = g_strdup_printf("file:%s/mig", dir);
    g_autofree char *migf = g_strdup_printf("%s/mig", dir);
    uint8_t tx[N], rx[N + 64];
    size_t sent = 0, got = 0;
    unsigned irqs = 0, spurious = 0;
    bool snapped = false;
    Pipes p, q, *cur = &p;

    for (unsigned i = 0; i < N; i++) {
        tx[i] = 'A' + i % 26;
    }
    pipes_open(&p, extra);
    qtest_irq_intercept_out_named(p.qts, UART8_PATH, "sysbus-irq");
    omap8250_console_up(p.qts);
    g_assert_false(qtest_get_irq(p.qts, 0));
    /* uart_start_tx(): THRI on, the THR interrupt comes at once */
    wb(p.qts, IER, 0x07);

    while (got < N && t < limit) {
        ssize_t r;

        if (qtest_get_irq(cur->qts, 0)) {
            uint8_t iir = rb(cur->qts, IIR), lsr = rb(cur->qts, LSR);

            irqs++;
            if ((iir & 0x3f) == 0x02 && (lsr & 0x20)) {
                /* serial8250_tx_chars(): up to tx_loadsz = 64 */
                for (unsigned k = 0; k < 64 && sent < N; k++) {
                    wb(cur->qts, THR, tx[sent++]);
                }
                if (sent == N) {
                    wb(cur->qts, IER, 0x05);    /* __stop_tx() */
                }
            } else {
                spurious++;
                g_assert_cmpuint(spurious, <, 1000);
            }
        } else {
            qtest_clock_step(cur->qts, step);
            t += step;
        }
        while ((r = read(cur->out, rx + got, sizeof(rx) - got)) > 0) {
            got += r;
        }
        if (!snapped && sent >= SNAP_AT && !qtest_get_irq(cur->qts, 0) &&
            rb(cur->qts, TXFIFO_LVL) > 8) {
            /* a character under way, more in the TX FIFO */
            int64_t now = qtest_clock_step(cur->qts, 130000);

            t += 130000;
            g_assert_cmphex(rb(cur->qts, LSR) & 0x60, ==, 0x00);
            g_test_message("snapshot at %" PRIu64 " us: sent %zu, at the "
                           "chardev %zu, TX FIFO %u", t / 1000, sent, got,
                           rb(cur->qts, TXFIFO_LVL));
            qtest_qmp_assert_success(p.qts, "{ 'execute': 'stop' }");
            if (route == SNAP_LOADVM) {
                snap_hmp(p.qts, "savevm s1");
                snap_hmp(p.qts, "info snapshots");
                snap_hmp(p.qts, "loadvm s1");
                snap_hmp(p.qts, "delvm s1");
                qtest_qmp_assert_success(p.qts, "{ 'execute': 'cont' }");
            } else {
                /* the clock as the last step left it (a step of 0 is FAIL) */
                qtest_qmp_assert_success(p.qts, "{ 'execute': 'migrate',"
                                         " 'arguments': { 'uri': %s } }",
                                         mig);
                snap_wait_migration(p.qts);
                while ((r = read(p.out, rx + got, sizeof(rx) - got)) > 0) {
                    got += r;
                }
                pipes_open(&q, "-incoming defer");
                qtest_irq_intercept_out_named(q.qts, UART8_PATH,
                                              "sysbus-irq");
                /* qtest's clock is not migrated (accel/qtest) */
                qtest_clock_set(q.qts, now);
                qtest_qmp_assert_success(q.qts, "{ 'execute': "
                                         "'migrate-incoming', 'arguments':"
                                         " { 'uri': %s } }", mig);
                snap_wait_migration(q.qts);
                qtest_qmp_assert_success(q.qts, "{ 'execute': 'cont' }");
                cur = &q;
            }
            snapped = true;
        }
    }
    g_test_message("%s: sent %zu, at the chardev %zu of %u, %u interrupts "
                   "(%u without THR), %" PRIu64 " us; IIR %02x LSR %02x "
                   "IER %02x TX FIFO %u, line %d",
                   route == SNAP_LOADVM ? "loadvm" : "file", sent, got, N,
                   irqs, spurious, t / 1000, rb(cur->qts, IIR),
                   rb(cur->qts, LSR), rb(cur->qts, IER),
                   rb(cur->qts, TXFIFO_LVL), qtest_get_irq(cur->qts, 0));
    g_assert_true(snapped);
    g_assert_cmpuint(sent, ==, N);
    g_assert_cmpuint(got, ==, N);
    g_assert(memcmp(tx, rx, N) == 0);
    if (cur == &q) {
        pipes_close(&q);
    }
    pipes_close(&p);
    unlink(img);
    unlink(migf);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-uart-func/mdr1-disable", test_mdr1_disable);
    qtest_add_func("/j784s4-uart-func/ecr", test_ecr);
    qtest_add_func("/j784s4-uart-func/rx-timeout", test_rx_timeout);
    qtest_add_func("/j784s4-uart-func/autobaud", test_autobaud);
    qtest_add_func("/j784s4-uart-func/seq-flow", test_seq_flow);
    qtest_add_func("/j784s4-uart-func/special-char", test_special_char);
    qtest_add_func("/j784s4-uart-func/modem-irq", test_modem_irq);
    qtest_add_func("/j784s4-uart-func/wakeup", test_wakeup);
    qtest_add_func("/j784s4-uart-func/ier2", test_ier2);
    qtest_add_func("/j784s4-uart-func/dma", test_dma);
    qtest_add_func("/j784s4-uart-func/dma-edges", test_dma_edges);
    qtest_add_func("/j784s4-uart-func/dma-hold", test_dma_hold);
    qtest_add_func("/j784s4-uart-func/line", test_line);
    qtest_add_func("/j784s4-uart-func/rs485", test_rs485);
    qtest_add_func("/j784s4-uart-func/ir-stub", test_ir_stub);
    qtest_add_func("/j784s4-uart-func/fcr-tx-trig", test_fcr_tx_trig);
    qtest_add_func("/j784s4-uart-func/tx-pacing", test_tx_pacing);
    qtest_add_func("/j784s4-uart-func/tx-pacing-off", test_tx_pacing_off);
    qtest_add_func("/j784s4-uart-func/modem-inputs", test_modem_inputs);
    qtest_add_func("/j784s4-uart-func/rx-overrun", test_rx_overrun);
    for (unsigned i = 0; i < ARRAY_SIZE(loop_rates); i++) {
        g_autofree char *name = g_strdup_printf(
            "/j784s4-uart-func/loop-transfer/%u", loop_rates[i].baud);

        qtest_add_data_func(name, &loop_rates[i], test_loop_transfer);
    }
    qtest_add_func("/j784s4-uart-func/loop-clear", test_loop_clear);
    qtest_add_func("/j784s4-uart-func/loop-late", test_loop_late);
    qtest_add_data_func("/j784s4-uart-func/snapshot-tx/loadvm",
                        GINT_TO_POINTER(SNAP_LOADVM), test_snapshot_tx);
    qtest_add_data_func("/j784s4-uart-func/snapshot-tx/migrate-file",
                        GINT_TO_POINTER(SNAP_FILE), test_snapshot_tx);
    return g_test_run();
}
