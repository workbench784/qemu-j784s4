/*
 * QTests for the J784S4's UARTs (ti-am64-uart with "ti-regs")
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI's register bank beside the 16550 core (J784S4 TRM SPRUJ52, UART
 * registers): configuration mode B behind LCR = 0xBF (EFR, XON/XOFF), TCR
 * and TLR, MDR1, SCR, SSR, MVR, SYSS, WER, the FIFO levels; and the
 * transmit path as TI's 8250_omap drives it (64 bytes per THRE interrupt)
 * while the chardev pushes back: with the FIFO on, no byte may be lost.
 * Then what acts on TI's bank: RX/TX trigger levels (FCR, TLR, SCR[7:6]),
 * auto-RTS and auto-CTS, XON/XOFF both ways, EFR2[6] periodic timeouts.
 * Last, which UART each QEMU serial port is, by default and with
 * console-uart.
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"
#define UART8           0x02880000ULL   /* main_uart8, serial_hd(0) */
#define REG(n)          (UART8 + ((n) << 2))
#define THR             REG(0)
#define IER             REG(1)
#define FCR             REG(2)
#define IIR             REG(2)
#define EFR             REG(2)
#define LCR             REG(3)
#define MCR             REG(4)
#define XON1            REG(4)
#define LSR             REG(5)
#define XON2            REG(5)
#define TCR             REG(6)
#define XOFF1           REG(6)
#define TLR             REG(7)
#define XOFF2           REG(7)
#define MDR1            (UART8 + 0x20)
#define SCR             (UART8 + 0x40)
#define SSR             (UART8 + 0x44)
#define MVR             (UART8 + 0x50)
#define SYSS            (UART8 + 0x58)
#define WER             (UART8 + 0x5c)
#define RXFIFO_LVL      (UART8 + 0x64)
#define TXFIFO_LVL      (UART8 + 0x68)
#define MDR3            (UART8 + 0x80)

#define LCR_CONF_A      0x80
#define LCR_CONF_B      0xbf
#define LCR_8N1         0x03
#define EFR_ECB         0x10
#define MCR_TCRTLR      0x40
#define LSR_THRE        0x20
#define IER_RDI         0x01
#define IER_THRI        0x02
#define IER_RLSI        0x04

static void wb(QTestState *qts, uint64_t a, uint8_t v)
{
    qtest_writeb(qts, a, v);
}

static uint8_t rb(QTestState *qts, uint64_t a)
{
    return qtest_readb(qts, a);
}

/* What 8250_omap's omap8250_restore_regs() does, in short */
static void enable_fifo_as_linux(QTestState *qts)
{
    wb(qts, LCR, LCR_CONF_B);
    wb(qts, EFR, EFR_ECB);
    wb(qts, LCR, LCR_CONF_A);
    wb(qts, MCR, MCR_TCRTLR);
    wb(qts, FCR, 0x01);             /* FIFO on, both triggers lowest */
    wb(qts, LCR, LCR_CONF_B);
    wb(qts, TCR, 0xd4);             /* restore 52, halt 16 */
    wb(qts, TLR, 0xc0);             /* RX trigger 48 */
    wb(qts, LCR, 0);
    wb(qts, MCR, 0);
    wb(qts, LCR, LCR_CONF_B);
    wb(qts, EFR, EFR_ECB);          /* priv->efr: no flow control */
    wb(qts, XON1, 0x11);
    wb(qts, XOFF1, 0x13);
    wb(qts, LCR, LCR_8N1);
    wb(qts, MDR1, 0);               /* 16x mode */
}

static void test_conf_b_bank(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* Out of reset: FIFO off, EFR 0 */
    g_assert_cmphex(rb(qts, IIR) & 0xc0, ==, 0);
    wb(qts, LCR, LCR_CONF_B);
    g_assert_cmphex(rb(qts, EFR), ==, 0);
    enable_fifo_as_linux(qts);

    /* The EFR write did not land in FCR: the FIFO stays on */
    g_assert_cmphex(rb(qts, IIR) & 0xc0, ==, 0xc0);
    /* XON1 = 0x11 did not land in MCR (it would set DTR and loopback) */
    g_assert_cmphex(rb(qts, MCR), ==, 0);
    g_assert_cmphex(rb(qts, LCR), ==, LCR_8N1);

    wb(qts, LCR, LCR_CONF_B);
    g_assert_cmphex(rb(qts, EFR), ==, EFR_ECB);
    g_assert_cmphex(rb(qts, XON1), ==, 0x11);
    g_assert_cmphex(rb(qts, XOFF1), ==, 0x13);
    wb(qts, XON2, 0x5a);
    wb(qts, XOFF2, 0xa5);
    g_assert_cmphex(rb(qts, XON2), ==, 0x5a);
    g_assert_cmphex(rb(qts, XOFF2), ==, 0xa5);
    /* DLL/DLH stay the core's divisor latch in mode B */
    wb(qts, REG(0), 0x1a);
    wb(qts, REG(1), 0x00);
    g_assert_cmphex(rb(qts, REG(0)), ==, 0x1a);

    /* TCR/TLR: with EFR[4] and MCR[6], in any mode */
    wb(qts, LCR, LCR_8N1);
    wb(qts, MCR, MCR_TCRTLR | 0x03);
    g_assert_cmphex(rb(qts, MCR), ==, MCR_TCRTLR | 0x03);
    g_assert_cmphex(rb(qts, TCR), ==, 0xd4);
    g_assert_cmphex(rb(qts, TLR), ==, 0xc0);
    wb(qts, MCR, 0x03);
    g_assert_cmphex(rb(qts, REG(7)), ==, 0);    /* SPR again */
    wb(qts, REG(7), 0x42);
    g_assert_cmphex(rb(qts, REG(7)), ==, 0x42);

    /* IER[7:4] needs EFR[4]; the core keeps IER[3:0] */
    wb(qts, IER, 0x15);
    g_assert_cmphex(rb(qts, IER), ==, 0x15);
    wb(qts, LCR, LCR_CONF_B);
    wb(qts, EFR, 0);
    wb(qts, LCR, LCR_8N1);
    wb(qts, IER, 0x25);
    g_assert_cmphex(rb(qts, IER), ==, 0x15);
    wb(qts, IER, 0);

    /* Linux's mode A FCR write with FE clear turns the FIFO off again */
    wb(qts, LCR, LCR_CONF_A);
    wb(qts, FCR, 0x06);
    wb(qts, LCR, LCR_8N1);
    g_assert_cmphex(rb(qts, IIR) & 0xc0, ==, 0);

    qtest_quit(qts);
}

static void test_ti_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, MVR), ==, 0x47424e03);
    g_assert_cmphex(qtest_readl(qts, SYSS) & 1, ==, 1);
    g_assert_cmphex(rb(qts, MDR1), ==, 0x07);
    wb(qts, MDR1, 0);
    g_assert_cmphex(rb(qts, MDR1), ==, 0);
    g_assert_cmphex(rb(qts, WER), ==, 0xff);
    wb(qts, WER, 0x7f);
    g_assert_cmphex(rb(qts, WER), ==, 0x7f);
    wb(qts, SCR, 0xc8);
    g_assert_cmphex(rb(qts, SCR), ==, 0xc8);
    g_assert_cmphex(rb(qts, SSR), ==, 0x04);
    wb(qts, MDR3, 0x18);
    g_assert_cmphex(rb(qts, MDR3), ==, 0x18);
    g_assert_cmphex(rb(qts, RXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(qts, TXFIFO_LVL), ==, 0);
    /* The other UARTs have the bank too */
    g_assert_cmphex(qtest_readl(qts, 0x40a00050ULL), ==, 0x47424e03);
    g_assert_cmphex(qtest_readl(qts, 0x42300050ULL), ==, 0x47424e03);
    qtest_quit(qts);
}

/*
 * Send @n pattern bytes the way 8250_omap's serial8250_tx_chars() does:
 * on THRE, up to 64 bytes without looking at LSR. The console chardev is a
 * pipe shrunk to 4 KiB that the test reads only when THRE is clear, so
 * QEMU's write keeps failing with EAGAIN and serial.c holds bytes for
 * retry. Returns the number of bytes received.
 */
static size_t flood(bool fifo, size_t n, uint8_t *got)
{
    g_autofree char *dir = g_dir_make_tmp("ti-k3-uart-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/con", dir);
    g_autofree char *in = g_strdup_printf("%s.in", path);
    g_autofree char *out = g_strdup_printf("%s.out", path);
    QTestState *qts;
    size_t sent = 0, recvd = 0;
    gint64 deadline;
    int fd;

    g_assert(dir);
    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    qts = qtest_initf(MACHINE_ARGS " -chardev pipe,id=con,path=%s "
                      "-serial chardev:con", path);
    fd = open(out, O_RDONLY | O_NONBLOCK);
    g_assert_cmpint(fd, >=, 0);
#ifdef F_SETPIPE_SZ
    fcntl(fd, F_SETPIPE_SZ, 4096);
#endif
    if (fifo) {
        enable_fifo_as_linux(qts);
    } else {
        wb(qts, LCR, LCR_8N1);
        wb(qts, MDR1, 0);           /* 16x mode */
    }
    deadline = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (recvd < n && g_get_monotonic_time() < deadline) {
        if (sent < n && (rb(qts, LSR) & LSR_THRE)) {
            for (int i = 0; i < 64 && sent < n; i++, sent++) {
                wb(qts, THR, sent * 7 % 251);
            }
            continue;
        }
        if (sent == n || !(rb(qts, LSR) & LSR_THRE)) {
            ssize_t r = read(fd, got + recvd, n - recvd);

            if (r > 0) {
                recvd += r;
            } else {
                /*
                 * Nothing in the pipe: the transmitter takes a character
                 * time per byte (the divisor is 0 here: 3500 baud, 2.9 ms)
                 */
                qtest_clock_step(qts, 3 * 1000 * 1000);
                if (sent == n && (rb(qts, LSR) & 0x40)) {  /* TEMT: all sent */
                    r = read(fd, got + recvd, n - recvd);
                    if (r <= 0) {
                        break;
                    }
                    recvd += r;
                }
            }
        }
    }
    close(fd);
    qtest_quit(qts);
    unlink(in);
    unlink(out);
    rmdir(dir);
    return recvd;
}

static void test_tx_flood(void)
{
    const size_t n = 20000;
    g_autofree uint8_t *got = g_malloc0(n);
    size_t recvd = flood(true, n, got);

    g_assert_cmpuint(recvd, ==, n);
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(got[i], ==, i * 7 % 251);
    }
}

/* The FIFO left off (as before "ti-regs"): bytes are lost; measured only */
static void test_tx_flood_fifo_off(void)
{
    const size_t n = 20000;
    g_autofree uint8_t *got = g_malloc0(n);
    size_t recvd = flood(false, n, got);

    g_test_message("FIFO off, 64 bytes per THRE: %zu of %zu bytes arrived",
                   recvd, n);
    g_assert_cmpuint(recvd, <=, n);
}

/*
 * The THR interrupt on TI's UART is a level (SPRUJ52E table 12-72: "Write
 * to the UART_THR until the interrupt condition disappears"): reading IIR
 * must not clear it. The sequence is the one that stopped Linux's console:
 * bytes below the trigger sit until the RX timeout (IIR 0xCC), the handler
 * drains them, start_tx on another CPU enables THRI, and 8250_omap's
 * erratum i2310 workaround reads IIR once more because RX_LVL is 0. On the
 * 16550 core that read consumed the THR interrupt and output stopped.
 */
static void test_thr_irq_iir_read(void)
{
    g_autofree char *dir = g_dir_make_tmp("ti-k3-uart-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/con", dir);
    g_autofree char *in = g_strdup_printf("%s.in", path);
    g_autofree char *out = g_strdup_printf("%s.out", path);
    const uint8_t typed = 'l';
    QTestState *qts;
    gint64 deadline;
    int fd;

    g_assert(dir);
    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    qts = qtest_initf(MACHINE_ARGS " -chardev pipe,id=con,path=%s "
                      "-serial chardev:con", path);
    enable_fifo_as_linux(qts);
    wb(qts, LCR, LCR_CONF_A);
    wb(qts, REG(0), 26);            /* 115200 baud from 3 MHz */
    wb(qts, REG(1), 0);
    wb(qts, LCR, LCR_8N1);
    wb(qts, IER, IER_RLSI | IER_RDI);

    /*
     * One byte typed, below the RX trigger (the core triggers at 1, as
     * the TLR granularity is not modelled; Linux asks for 48): it waits
     * in the FIFO until the RX timeout.
     */
    fd = open(in, O_WRONLY | O_NONBLOCK);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, &typed, 1), ==, 1);
    deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!rb(qts, RXFIFO_LVL) && g_get_monotonic_time() < deadline) {
        qtest_clock_step(qts, 1000);
        g_usleep(1000);
    }
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 1);
    qtest_clock_step(qts, 10 * 1000 * 1000);        /* > 4 char times */
    g_assert_cmphex(rb(qts, IIR), ==, 0xcc);        /* RX timeout */
    g_assert_cmphex(rb(qts, REG(0)), ==, typed);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(qts, IIR), ==, 0xc1);        /* nothing pending */

    /* start_tx on the other CPU: THRI on, TX FIFO empty */
    wb(qts, IER, IER_RLSI | IER_RDI | IER_THRI);
    /* erratum i2310 workaround: RX_LVL is 0, IIR read once more */
    g_assert_cmphex(rb(qts, IIR), ==, 0xc2);
    /* the THR interrupt is still there for the next IIR read */
    g_assert_cmphex(rb(qts, IIR), ==, 0xc2);
    /* writing THR is what clears it; the byte leaves, it comes back */
    wb(qts, THR, 'x');
    g_assert_cmphex(rb(qts, IIR), ==, 0xc2);
    wb(qts, IER, IER_RLSI | IER_RDI);               /* __stop_tx */
    g_assert_cmphex(rb(qts, IIR), ==, 0xc1);

    close(fd);
    qtest_quit(qts);
    unlink(in);
    unlink(out);
    rmdir(dir);
}

/* A J784S4 with main_uart8 on two named pipes the test holds */
typedef struct Pipes {
    QTestState *qts;
    char *dir, *path;
    int in, out;                /* QEMU's RX, QEMU's TX */
} Pipes;

#define SCR_TX_EMPTY    0x08
#define SCR_TX_GRANU1   0x40
#define SCR_RX_GRANU1   0x80
#define EFR_SW_TX1      0x08    /* transmit XON1/XOFF1 */
#define EFR_SW_RX1      0x02    /* receiver compares XON1/XOFF1 */
#define EFR_AUTO_RTS    0x40
#define EFR_AUTO_CTS    0x80
#define EFR2            (UART8 + 0x8c)
#define TIMEOUTL        (UART8 + 0x98)
#define TIMEOUTH        (UART8 + 0x9c)
#define XON             0x11
#define XOFF            0x13

static void pipes_open(Pipes *p)
{
    g_autofree char *in = NULL, *out = NULL;

    p->dir = g_dir_make_tmp("ti-k3-uart-XXXXXX", NULL);
    g_assert(p->dir);
    p->path = g_strdup_printf("%s/con", p->dir);
    in = g_strdup_printf("%s.in", p->path);
    out = g_strdup_printf("%s.out", p->path);
    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    p->qts = qtest_initf(MACHINE_ARGS " -chardev pipe,id=con,path=%s "
                         "-serial chardev:con", p->path);
    p->in = open(in, O_WRONLY | O_NONBLOCK);
    p->out = open(out, O_RDONLY | O_NONBLOCK);
    g_assert_cmpint(p->in, >=, 0);
    g_assert_cmpint(p->out, >=, 0);
    enable_fifo_as_linux(p->qts);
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

/* Write a TI-bank register behind LCR = 0xBF with TCR/TLR reachable */
static void conf_b(QTestState *qts, uint64_t reg, uint8_t v, uint8_t efr)
{
    wb(qts, LCR, LCR_CONF_B);
    wb(qts, EFR, efr | EFR_ECB);
    wb(qts, LCR, 0);
    wb(qts, MCR, MCR_TCRTLR);
    if (reg) {
        wb(qts, reg, v);
    }
    wb(qts, MCR, 0);
    wb(qts, LCR, LCR_8N1);
}

static void feed(Pipes *p, size_t n, uint8_t first)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t c = first + i;

        g_assert_cmpint(write(p->in, &c, 1), ==, 1);
    }
}

/* Let QEMU's main loop take what it will; the RX FIFO level after it */
static unsigned settle(Pipes *p, unsigned want)
{
    gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    unsigned lvl;

    while ((lvl = rb(p->qts, RXFIFO_LVL)) != want &&
           g_get_monotonic_time() < deadline) {
        g_usleep(1000);
    }
    /* and a while longer, to see that no more comes */
    for (int i = 0; i < 50; i++) {
        g_usleep(1000);
        lvl = rb(p->qts, RXFIFO_LVL);
    }
    return lvl;
}

static size_t drain_out(Pipes *p, uint8_t *buf, size_t max, size_t want)
{
    gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    size_t got = 0;

    while (got < max && g_get_monotonic_time() < deadline) {
        ssize_t r = read(p->out, buf + got, max - got);

        if (r > 0) {
            got += r;
        } else if (got >= want) {
            break;
        } else {
            /*
             * a character takes its time on the line (the divisor is 0
             * here: 3500 baud, 2.9 ms)
             */
            qtest_clock_step(p->qts, 3 * 1000 * 1000);
            g_usleep(1000);
        }
    }
    return got;
}

/* RX trigger: TLR[7:4] x 4, FCR[7:6] (8/16/56/60), or 1-granular */
static void rx_trigger_case(uint8_t scr, uint8_t tlr, uint8_t fcr,
                            unsigned trig)
{
    Pipes p;

    pipes_open(&p);
    wb(p.qts, SCR, scr);
    conf_b(p.qts, TLR, tlr, 0);
    wb(p.qts, FCR, fcr | 0x01);
    wb(p.qts, IER, IER_RDI);
    feed(&p, trig - 1, 'a');
    g_assert_cmpuint(settle(&p, trig - 1), ==, trig - 1);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc1);      /* below trigger */
    feed(&p, 1, 'a' + trig - 1);
    g_assert_cmpuint(settle(&p, trig), ==, trig);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc4);      /* data available */
    for (unsigned i = 0; i < trig; i++) {
        g_assert_cmphex(rb(p.qts, THR), ==, (uint8_t)('a' + i));
    }
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc1);
    pipes_close(&p);
}

static void test_rx_trigger(void)
{
    rx_trigger_case(0, 0xc0, 0x00, 48);                 /* TLR 12 x 4 */
    rx_trigger_case(0, 0x00, 0x40, 16);                 /* FCR: 16 */
    rx_trigger_case(SCR_RX_GRANU1, 0xc0, 0x00, 48);     /* Linux's */
    rx_trigger_case(SCR_RX_GRANU1, 0x30, 0x80, 14);     /* 3 << 2 | 2 */
}

/* Auto-RTS: no byte taken from the chardev from TCR's halt level on */
static void test_auto_rts(void)
{
    Pipes p;

    pipes_open(&p);
    conf_b(p.qts, TCR, 0x4d, EFR_AUTO_RTS);     /* restore 16, halt 52 */
    wb(p.qts, LCR, LCR_CONF_B);
    wb(p.qts, EFR, EFR_ECB | EFR_AUTO_RTS);
    wb(p.qts, LCR, LCR_8N1);
    feed(&p, 100, 0);
    g_assert_cmpuint(settle(&p, 52), ==, 52);   /* not 64: RTS off */
    for (unsigned i = 0; i < 35; i++) {
        g_assert_cmpuint(rb(p.qts, THR), ==, i);
    }
    g_assert_cmpuint(settle(&p, 17), ==, 17);   /* above restore: still off */
    g_assert_cmpuint(rb(p.qts, THR), ==, 35);   /* 16: RTS on again */
    g_assert_cmpuint(settle(&p, 52), ==, 52);
    for (unsigned i = 36; i < 100; i++) {
        gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;

        while (!rb(p.qts, RXFIFO_LVL) && g_get_monotonic_time() < deadline) {
            g_usleep(1000);
        }
        g_assert_cmpuint(rb(p.qts, RXFIFO_LVL), <=, 52);
        g_assert_cmpuint(rb(p.qts, THR), ==, i);    /* none lost */
    }
    g_assert_cmpuint(rb(p.qts, RXFIFO_LVL), ==, 0);
    pipes_close(&p);
}

static void set_cts(Pipes *p, bool on)
{
    QDict *r = qtest_qmp(p->qts, "{'execute': 'qom-set', 'arguments': "
                         "{'path': '/machine/soc/main-uart[8]', "
                         "'property': 'cts', 'value': %i}}", on);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * Auto-CTS with CTS off: the TX FIFO fills, and the THR interrupt follows
 * the TX trigger (8 spaces here, TX_EMPTY off) as a level.
 */
static void test_auto_cts_tx_trigger(void)
{
    uint8_t buf[80];
    Pipes p;

    pipes_open(&p);
    wb(p.qts, LCR, LCR_CONF_B);
    wb(p.qts, EFR, EFR_ECB | EFR_AUTO_CTS);
    wb(p.qts, LCR, LCR_8N1);
    set_cts(&p, false);
    wb(p.qts, IER, IER_THRI);
    for (unsigned i = 0; i < 56; i++) {
        wb(p.qts, THR, i);
    }
    g_assert_cmpuint(rb(p.qts, TXFIFO_LVL), ==, 56);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc2);      /* 8 spaces left */
    wb(p.qts, THR, 56);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc1);      /* 7: below trigger */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    /* TX_EMPTY: the THR interrupt waits for an empty FIFO */
    wb(p.qts, SCR, SCR_TX_EMPTY);
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc1);
    set_cts(&p, true);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 57), ==, 57);
    for (unsigned i = 0; i < 57; i++) {
        g_assert_cmpuint(buf[i], ==, i);
    }
    g_assert_cmphex(rb(p.qts, IIR), ==, 0xc2);      /* empty */
    pipes_close(&p);
}

/* EFR[1]: a received XOFF1 stops the transmitter, XON1 starts it */
static void test_xoff_received(void)
{
    uint8_t buf[8], c = XOFF;
    Pipes p;

    pipes_open(&p);
    wb(p.qts, LCR, LCR_CONF_B);
    wb(p.qts, EFR, EFR_ECB | EFR_SW_RX1);
    wb(p.qts, LCR, LCR_8N1);
    g_assert_cmpint(write(p.in, &c, 1), ==, 1);
    feed(&p, 1, 'z');
    g_assert_cmpuint(settle(&p, 1), ==, 1);         /* XOFF not stored */
    g_assert_cmphex(rb(p.qts, THR), ==, 'z');
    wb(p.qts, THR, 'a');
    wb(p.qts, THR, 'b');
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    g_assert_cmphex(rb(p.qts, LSR) & 0x40, ==, 0);  /* TEMT: not sent */
    c = XON;
    g_assert_cmpint(write(p.in, &c, 1), ==, 1);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmpmem(buf, 2, "ab", 2);
    g_assert_cmpuint(rb(p.qts, RXFIFO_LVL), ==, 0); /* XON not stored */
    pipes_close(&p);
}

/* EFR[3]: two XOFF1 sent at TCR's halt level, two XON1 at restore */
static void test_xoff_sent(void)
{
    uint8_t buf[8];
    Pipes p;

    pipes_open(&p);
    conf_b(p.qts, TCR, 0x4d, EFR_SW_TX1);
    wb(p.qts, LCR, LCR_CONF_B);
    wb(p.qts, EFR, EFR_ECB | EFR_SW_TX1);
    wb(p.qts, XON1, XON);
    wb(p.qts, XOFF1, XOFF);
    wb(p.qts, LCR, LCR_8N1);
    feed(&p, 51, 0);
    g_assert_cmpuint(settle(&p, 51), ==, 51);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    feed(&p, 9, 51);
    g_assert_cmpuint(settle(&p, 60), ==, 60);   /* the peer may go on */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmphex(buf[0], ==, XOFF);
    g_assert_cmphex(buf[1], ==, XOFF);
    for (unsigned i = 0; i < 43; i++) {
        g_assert_cmpuint(rb(p.qts, THR), ==, i);
    }
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);   /* 17 */
    g_assert_cmpuint(rb(p.qts, THR), ==, 43);                       /* 16 */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmphex(buf[0], ==, XON);
    g_assert_cmphex(buf[1], ==, XON);
    pipes_close(&p);
}

/*
 * EFR[3:2] = 3: XOFF1 then XOFF2 at the halt level, XON1 then XON2 at
 * restore (TRM SPRUJ52E Table 12-88 note 1: "transmitted ... sequentially
 * with XON1/XOFF1 followed by XON2/XOFF2").
 */
#define EFR_SW_TX12     0x0c
#define XON_2           0x12
#define XOFF_2          0x14

static void test_xoff_sent_pair(void)
{
    uint8_t buf[8];
    Pipes p;

    pipes_open(&p);
    conf_b(p.qts, TCR, 0x4d, EFR_SW_TX12);
    wb(p.qts, LCR, LCR_CONF_B);
    wb(p.qts, EFR, EFR_ECB | EFR_SW_TX12);
    wb(p.qts, XON1, XON);
    wb(p.qts, XOFF1, XOFF);
    wb(p.qts, XON2, XON_2);
    wb(p.qts, XOFF2, XOFF_2);
    wb(p.qts, LCR, LCR_8N1);
    feed(&p, 51, 0);
    g_assert_cmpuint(settle(&p, 51), ==, 51);
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);
    feed(&p, 9, 51);
    g_assert_cmpuint(settle(&p, 60), ==, 60);   /* the peer may go on */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmphex(buf[0], ==, XOFF);
    g_assert_cmphex(buf[1], ==, XOFF_2);
    for (unsigned i = 0; i < 43; i++) {
        g_assert_cmpuint(rb(p.qts, THR), ==, i);
    }
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 0), ==, 0);   /* 17 */
    g_assert_cmpuint(rb(p.qts, THR), ==, 43);                       /* 16 */
    g_assert_cmpuint(drain_out(&p, buf, sizeof(buf), 2), ==, 2);
    g_assert_cmphex(buf[0], ==, XON);
    g_assert_cmphex(buf[1], ==, XON_2);
    pipes_close(&p);
}

/* EFR2[6]: RX timeouts with the FIFO empty, every TIMEOUTH:L bit times */
static void test_efr2_periodic_timeout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    enable_fifo_as_linux(qts);
    wb(qts, LCR, LCR_CONF_A);
    wb(qts, REG(0), 26);            /* 115200 baud from 3 MHz */
    wb(qts, REG(1), 0);
    wb(qts, LCR, LCR_8N1);
    wb(qts, IER, IER_RLSI | IER_RDI);
    wb(qts, TIMEOUTL, 0x00);
    wb(qts, TIMEOUTH, 0x01);        /* 256 bits: 2.2 ms */
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(rb(qts, IIR), ==, 0xc1);        /* default: none */
    wb(qts, EFR2, 0x40);
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(rb(qts, IIR), ==, 0xc1);        /* not yet */
    qtest_clock_step(qts, 300 * 1000);
    g_assert_cmphex(rb(qts, IIR), ==, 0xcc);        /* the IIR read ... */
    g_assert_cmphex(rb(qts, IIR), ==, 0xc1);        /* ... cleared it */
    qtest_clock_step(qts, 2300 * 1000);
    g_assert_cmphex(rb(qts, IIR), ==, 0xcc);        /* periodic */
    wb(qts, EFR2, 0);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(rb(qts, RXFIFO_LVL), ==, 0);
    qtest_quit(qts);
}

/*
 * Which UART is which QEMU serial port: serial_hd(0) is the SoC's
 * console-uart (main_uart8 by default, any main UART by the property), 1 and
 * 2 are mcu_uart0 and wkup_uart0, then the other main UARTs in index
 * order. Each UART sends its own byte; each port's file must hold it.
 */
#define MAIN_UART(i)    (0x02800000ULL + (i) * 0x10000)
#define MCU_UART0       0x40a00000ULL
#define WKUP_UART0      0x42300000ULL

static void check_serial_order(const char *machine, int console)
{
    g_autofree char *dir = g_dir_make_tmp("ti-k3-uart-order-XXXXXX", NULL);
    GString *args = g_string_new(machine);
    uint64_t base[12];
    QTestState *qts;
    int n = 3;

    g_assert(dir);
    base[0] = MAIN_UART(console);
    base[1] = MCU_UART0;
    base[2] = WKUP_UART0;
    for (int i = 0; i < 10; i++) {
        if (i != console) {
            base[n++] = MAIN_UART(i);
        }
    }
    for (int i = 0; i < 12; i++) {
        g_string_append_printf(args, " -serial file:%s/s%d", dir, i);
    }
    qts = qtest_init(args->str);
    for (int i = 0; i < 12; i++) {
        wb(qts, base[i] + 0xc, LCR_8N1);
        wb(qts, base[i] + 0x20, 0);     /* MDR1: 16x (resets to 7: off) */
        wb(qts, base[i], 'a' + i);
    }
    /* the character's time on the line (the divisor is 0: 3500 baud) */
    qtest_clock_step(qts, 10 * 1000 * 1000);
    qtest_quit(qts);
    for (int i = 0; i < 12; i++) {
        g_autofree char *path = g_strdup_printf("%s/s%d", dir, i);
        g_autofree char *got = NULL;
        gsize len;

        g_assert_true(g_file_get_contents(path, &got, &len, NULL));
        g_assert_cmpuint(len, ==, 1);
        g_assert_cmpint(got[0], ==, 'a' + i);
        unlink(path);
    }
    rmdir(dir);
    g_string_free(args, true);
}

static void test_serial_order_evm(void)
{
    check_serial_order("-machine j784s4-evm", 8);
}

static void test_serial_order_console_uart(void)
{
    check_serial_order("-machine j784s4-evm,console-uart=2", 2);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-uart/conf-b-bank", test_conf_b_bank);
    qtest_add_func("/ti-k3-uart/ti-regs", test_ti_regs);
    qtest_add_func("/ti-k3-uart/tx-flood", test_tx_flood);
    qtest_add_func("/ti-k3-uart/tx-flood-fifo-off", test_tx_flood_fifo_off);
    qtest_add_func("/ti-k3-uart/thr-irq-iir-read", test_thr_irq_iir_read);
    qtest_add_func("/ti-k3-uart/rx-trigger", test_rx_trigger);
    qtest_add_func("/ti-k3-uart/auto-rts", test_auto_rts);
    qtest_add_func("/ti-k3-uart/auto-cts-tx-trigger",
                   test_auto_cts_tx_trigger);
    qtest_add_func("/ti-k3-uart/xoff-received", test_xoff_received);
    qtest_add_func("/ti-k3-uart/xoff-sent", test_xoff_sent);
    qtest_add_func("/ti-k3-uart/xoff-sent-pair", test_xoff_sent_pair);
    qtest_add_func("/ti-k3-uart/efr2-periodic-timeout",
                   test_efr2_periodic_timeout);
    qtest_add_func("/ti-k3-uart/serial-order-evm", test_serial_order_evm);
    qtest_add_func("/ti-k3-uart/serial-order-console-uart",
                   test_serial_order_console_uart);
    return g_test_run();
}
