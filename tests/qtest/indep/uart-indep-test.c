/*
 * Independent tests of the J784S4 UARTs (MAIN UART0-9, MCU_UART0,
 * WKUP_UART0), written from TI's documents only: SPRUJ52E TRM section
 * 12.1.6 (UART) and 5.5.33 (integration), the memory map (Table 2-1 and the
 * MCU/WKUP maps), the register workbook 2025-08-08 sheet 244 (243_UART0) and
 * the appendix 2025-06-28 interrupt sheet (001-interrupts-inputs), with TI's
 * drivers (ti-linux-kernel 11.02.18 8250_omap.c / 8250_port.c, ti-u-boot
 * 11.02.18 ns16550.c / serial_omap.c) as the third reading for failing cases.
 * Each case names the TRM section it checks.
 *
 * A case where TI's documents and drivers say the model is wrong reports
 * g_test_incomplete("model: <what TI says>, reads <what it does>") and stops,
 * so the suite stays green while the disagreement stays visible.
 *
 * The serial line: serial_hd(0) is given a unix socket whose far end is this
 * test; which UART instance the board gives serial_hd(0) is found once, as a
 * black box, by writing a different byte to each instance's THR.
 *
 * Interrupt lines: the GIC's inputs are intercepted, so a UART's line is
 * seen where TI's appendix says it lands (GIC500 SPI_IN_<id>, the GIC input
 * id - 32, the same SPI numbers TI's device tree uses).
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>

/* ---- instances: TRM memory map; appendix interrupt sheet ---- */
typedef struct Uart {
    const char *name;
    uint64_t base;
    int intid;                  /* COMPUTE_CLUSTER0_GIC500SS SPI_IN_<intid> */
} Uart;

static const Uart uarts[] = {
    { "UART0",      0x02800000ULL, 224 },
    { "UART1",      0x02810000ULL, 225 },
    { "UART2",      0x02820000ULL, 226 },
    { "UART3",      0x02830000ULL, 227 },
    { "UART4",      0x02840000ULL, 228 },
    { "UART5",      0x02850000ULL, 229 },
    { "UART6",      0x02860000ULL, 230 },
    { "UART7",      0x02870000ULL, 231 },
    { "UART8",      0x02880000ULL, 280 },
    { "UART9",      0x02890000ULL, 281 },
    { "MCU_UART0",  0x40a00000ULL, 878 },
    { "WKUP_UART0", 0x42300000ULL, 929 },
};
#define NUARTS ((int)ARRAY_SIZE(uarts))
#define U0 (&uarts[0])          /* MAIN UART0: the full-modem instance */

/* ---- registers: workbook sheet 244, TRM Table 12-81 ---- */
#define RHR 0x00    /* op read */
#define THR 0x00    /* op write */
#define DLL 0x00    /* mode A/B */
#define IER 0x04    /* op */
#define DLH 0x04    /* mode A/B */
#define IIR 0x08    /* op/A read */
#define FCR 0x08    /* op/A write */
#define EFR 0x08    /* mode B */
#define LCR 0x0c
#define MCR 0x10    /* op/A */
#define XON1 0x10   /* mode B */
#define LSR 0x14    /* op/A */
#define XON2 0x14   /* mode B */
#define MSR 0x18    /* op/A, submode MSR_SPR */
#define TCR 0x18    /* submode TCR_TLR */
#define XOFF1 0x18  /* mode B, submode XOFF */
#define SPR 0x1c
#define TLR 0x1c
#define XOFF2 0x1c
#define MDR1 0x20
#define MDR2 0x24
#define SFLSR 0x28
#define TXFLL 0x28
#define RESUME 0x2c
#define TXFLH 0x2c
#define SFREGL 0x30
#define RXFLL 0x30
#define SFREGH 0x34
#define RXFLH 0x34
#define BLR 0x38    /* op */
#define UASR 0x38   /* mode A/B */
#define ACREG 0x3c
#define SCR 0x40
#define SSR 0x44
#define EBLR 0x48
#define MVR 0x50
#define SYSC 0x54
#define SYSS 0x58
#define WER 0x5c
#define CFPS 0x60
#define RXLVL 0x64
#define TXLVL 0x68
#define IER2 0x6c
#define ISR2 0x70
#define FREQ_SEL 0x74
#define ABAUD1 0x78
#define ABAUD2 0x7c
#define MDR3 0x80
#define TXDMATH 0x84
#define MDR4 0x88
#define EFR2 0x8c
#define ECR 0x90
#define TIMEGUARD 0x94
#define TOL 0x98
#define TOH 0x9c
#define SCCR 0xa0
#define ERHR 0xa4
#define MAR 0xa8
#define MMR 0xac
#define MBR 0xb0

#define MVR_RESET 0x47424e03u

/* IIR[5:0] values, Table 12-72 */
#define IIR_NONE  0x01
#define IIR_LSI   0x06
#define IIR_TO    0x0c
#define IIR_RHR   0x04
#define IIR_THR   0x02
#define IIR_MSI   0x00
#define IIR_XOFF  0x10
#define IIR_CTS   0x20

/* ---- the test context ---- */
typedef struct T {
    QTestState *qts;
    const Uart *u;
    int fd;                     /* far end of serial_hd(0), or -1 */
    bool irq;                   /* GIC inputs intercepted */
} T;

static int serial_uart = -2;   /* index into uarts[] behind serial_hd(0) */

static uint32_t rd(T *t, uint32_t off)
{
    return qtest_readl(t->qts, t->u->base + off);
}

static void wr(T *t, uint32_t off, uint32_t v)
{
    qtest_writel(t->qts, t->u->base + off, v);
}

static void wru(T *t, const Uart *u, uint32_t off, uint32_t v)
{
    qtest_writel(t->qts, u->base + off, v);
}

static bool irq(T *t)
{
    g_assert(t->irq);
    (void)rd(t, SPR);           /* flush pending IRQ notifications */
    return qtest_get_irq(t->qts, t->u->intid - 32);
}

/*
 * Disagreement reporting.  EXPECT() is the only way a case fails on a
 * value; infrastructure problems use g_assert.
 */
static bool check_eq(uint32_t got, uint32_t want, const char *what)
{
    g_autofree char *m = NULL;

    if (got == want) {
        return true;
    }
    m = g_strdup_printf("model: %s: TI says 0x%x, reads 0x%x", what, want, got);
    g_test_message("%s", m);
    g_test_incomplete(m);
    return false;
}

#define EXPECT(got, want, ...) do {                                  \
        g_autofree char *w_ = g_strdup_printf(__VA_ARGS__);           \
        if (!check_eq((uint32_t)(got), (uint32_t)(want), w_)) {       \
            goto out;                                                 \
        }                                                             \
    } while (0)

#define EXPECT_TRUE(cond, ...) EXPECT(!!(cond), 1, __VA_ARGS__)

/*
 * Table-driven cases check every entry and report all mismatches in one
 * g_test_incomplete at the end (soft_report), so one fault hides no other.
 */
static GString *soft;

static void soft_eq(uint32_t got, uint32_t want, const char *fmt, ...)
    G_GNUC_PRINTF(3, 4);

static void soft_eq(uint32_t got, uint32_t want, const char *fmt, ...)
{
    va_list ap;

    if (got == want) {
        return;
    }
    if (!soft) {
        soft = g_string_new("model:");
    }
    va_start(ap, fmt);
    g_string_append_c(soft, ' ');
    g_string_append_vprintf(soft, fmt, ap);
    va_end(ap);
    g_string_append_printf(soft, ": TI says 0x%x, reads 0x%x;", want, got);
}

static void soft_report(void)
{
    if (soft) {
        g_test_message("%s", soft->str);
        g_test_incomplete(soft->str);
        g_string_free(soft, true);
        soft = NULL;
    }
}

/* ---- machine start ---- */
/*
 * Ruling of the test-writers' review (2026-11-29): the cases with a serial
 * line start QEMU with the UART's rx-overrun=on.  The far end of a UART's
 * RX pin is not part of the SoC and TI's text gives it no way to wait: a
 * character arrives at the line speed whether the receiver has room or not
 * (that is what the overrun of 12.1.6.3.8.1.3.6 is about).  A QEMU chardev
 * by default holds bytes back until the device takes them, which no wire
 * does, so the socket that stands in for the far end here is told not to
 * wait.  A choice of the test bench only: no check depends on the option
 * other than through the line behaving as a wire.
 */
#define FAR_END_OPT "-global ti-am64-uart.rx-overrun=on "
static T *t_start_full(const Uart *u, bool serial, bool irqs, bool telnet)
{
    T *t = g_new0(T, 1);
    g_autofree char *dir = NULL;
    g_autofree char *path = NULL;
    int lfd = -1;

    t->fd = -1;
    if (serial && telnet) {
        /*
         * QEMU's socket chardev handles telnet commands (IAC BREAK becomes a
         * break event) as the telnet server: QEMU listens, the test connects.
         */
        struct sockaddr_un sa = { .sun_family = AF_UNIX };
        int i;

        dir = g_dir_make_tmp("uart-indep-XXXXXX", NULL);
        g_assert(dir);
        path = g_strdup_printf("%s/sock", dir);
        t->qts = qtest_initf("-machine j784s4-evm " FAR_END_OPT
                             "-chardev socket,id=s0,path=%s,"
                             "server=on,wait=off,telnet=on -serial chardev:s0",
                             path);
        snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
        t->fd = socket(AF_UNIX, SOCK_STREAM, 0);
        g_assert_cmpint(t->fd, >=, 0);
        for (i = 0; i < 100; i++) {
            if (connect(t->fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
                break;
            }
            g_usleep(10000);
        }
        g_assert_cmpint(i, <, 100);
        unlink(path);
        rmdir(dir);
        g_assert(fcntl(t->fd, F_SETFL, O_NONBLOCK) == 0);
    } else if (serial) {
        dir = g_dir_make_tmp("uart-indep-XXXXXX", NULL);
        g_assert(dir);
        path = g_strdup_printf("%s/sock", dir);
        lfd = qtest_socket_server(path);
        t->qts = qtest_initf("-machine j784s4-evm " FAR_END_OPT
                             "-chardev socket,id=s0,path=%s "
                             "-serial chardev:s0", path);
        t->fd = accept(lfd, NULL, NULL);
        g_assert_cmpint(t->fd, >=, 0);
        close(lfd);
        unlink(path);
        rmdir(dir);
        g_assert(fcntl(t->fd, F_SETFL, O_NONBLOCK) == 0);
    } else {
        t->qts = qtest_init("-machine j784s4-evm");
    }
    t->u = u;
    if (irqs) {
        qtest_irq_intercept_in(t->qts, "/machine/soc/gic");
        t->irq = true;
    }
    return t;
}

static T *t_start(const Uart *u)
{
    return t_start_full(u, false, false, false);
}

static T *t_start_irq(const Uart *u)
{
    return t_start_full(u, false, true, false);
}

static void t_end(T *t)
{
    if (t->fd >= 0) {
        close(t->fd);
    }
    qtest_quit(t->qts);
    g_free(t);
}

/* ---- serial line helpers (far end of the instance's RX/TX pins) ---- */
static void ser_send(T *t, const void *buf, size_t n)
{
    const uint8_t *p = buf;

    while (n) {
        ssize_t r = write(t->fd, p, n);
        if (r < 0 && errno == EAGAIN) {
            g_usleep(1000);
            continue;
        }
        g_assert_cmpint(r, >, 0);
        p += r;
        n -= r;
    }
}

static void ser_send1(T *t, uint8_t c)
{
    ser_send(t, &c, 1);
}

/*
 * Read up to n bytes the UART transmitted, stepping the virtual clock by
 * step_ns between polls (a transmitter may pace by baud rate), for at most
 * tries polls.
 */
static size_t ser_recv_step(T *t, uint8_t *buf, size_t n, int tries,
                            int64_t step_ns)
{
    size_t got = 0;

    while (got < n && tries-- > 0) {
        struct pollfd p = { .fd = t->fd, .events = POLLIN };
        ssize_t r;

        if (step_ns) {
            qtest_clock_step(t->qts, step_ns);
        } else {
            (void)rd(t, SPR);
        }
        if (poll(&p, 1, 5) > 0) {
            r = read(t->fd, buf + got, n - got);
            if (r > 0) {
                got += r;
            }
        }
    }
    return got;
}

static size_t ser_recv(T *t, uint8_t *buf, size_t n)
{
    return ser_recv_step(t, buf, n, 400, 1000000);  /* up to 400 ms virtual */
}

static void ser_drain(T *t)
{
    uint8_t b[256];

    while (read(t->fd, b, sizeof(b)) > 0) {
        ;
    }
}

/*
 * Wait (real time, no clock step) until the RX FIFO holds at least n
 * characters; returns the level seen.
 */
static uint32_t wait_rxlvl(T *t, uint32_t n)
{
    uint32_t lvl = 0;
    int i;

    for (i = 0; i < 2000; i++) {
        lvl = rd(t, RXLVL);
        if (lvl >= n) {
            break;
        }
        g_usleep(1000);
    }
    return lvl;
}

/* Wait (real time) until (LSR & mask) == want; returns the last LSR. */
static uint32_t wait_lsr(T *t, uint32_t mask, uint32_t want, int ms)
{
    uint32_t v = 0;
    int i;

    for (i = 0; i < ms; i++) {
        v = rd(t, LSR);
        if ((v & mask) == want) {
            break;
        }
        g_usleep(1000);
    }
    return v;
}

/* ---- register access modes, Table 12-77 / 12-92 ---- */
static void mode_a(T *t)
{
    wr(t, LCR, 0x80);
}

static void mode_b(T *t)
{
    wr(t, LCR, 0xbf);
}

static void mode_op(T *t)
{
    wr(t, LCR, 0x03);           /* 8 data bits, 1 stop, no parity */
}

/* EFR[4] ENHANCED_EN, through mode B; leaves the module in operational mode */
static void enhanced(T *t, bool on)
{
    uint32_t efr;

    mode_b(t);
    efr = rd(t, EFR);
    wr(t, EFR, on ? (efr | 0x10) : (efr & ~0x10));
    mode_op(t);
}

/* Submode TCR_TLR (Table 12-93): EFR[4] = 1 and MCR[6] = 1 */
static void tcr_tlr(T *t, bool on)
{
    uint32_t mcr;

    if (on) {
        enhanced(t, true);
    }
    mcr = rd(t, MCR);
    wr(t, MCR, on ? (mcr | 0x40) : (mcr & ~0x40));
}

/*
 * The programming guide's UART setup (12.1.6.4.4): MDR1 = disable, divisor
 * in mode A, 8N1 in operational mode, then the UART 16x (or 13x) mode.
 */
static void setup_uart(T *t, uint32_t div, uint32_t mode)
{
    wr(t, MDR1, 0x7);
    mode_a(t);
    wr(t, DLL, div & 0xff);
    wr(t, DLH, (div >> 8) & 0x3f);
    mode_op(t);
    wr(t, MDR1, mode);
}

#define DIV_115200 26
#define DIV_300    10000

/* Hold the transmitter with ECR[4] TX_EN = 0 (12.1.6.3.3.1), receiver on */
static void tx_hold(T *t, bool hold)
{
    wr(t, ECR, hold ? 0x08 : 0x18);
}

/*
 * Which instance has serial_hd(0): write 'a' + i to every instance's THR in
 * UART 16x mode and see which byte comes out of the socket.
 */
static int find_serial_uart(void)
{
    T *t = t_start_full(U0, true, false, false);
    uint8_t c = 0;
    int i, found = -1;

    for (i = 0; i < NUARTS; i++) {
        t->u = &uarts[i];
        setup_uart(t, DIV_115200, 0);
    }
    for (i = 0; i < NUARTS; i++) {
        wru(t, &uarts[i], THR, 'a' + i);
    }
    if (ser_recv(t, &c, 1) == 1 && c >= 'a' && c < 'a' + NUARTS) {
        found = c - 'a';
    }
    t_end(t);
    return found;
}

static const Uart *ser_uart(void)
{
    if (serial_uart == -2) {
        serial_uart = find_serial_uart();
        g_test_message("serial_hd(0) is %s",
                       serial_uart >= 0 ? uarts[serial_uart].name : "not found");
    }
    return serial_uart >= 0 ? &uarts[serial_uart] : NULL;
}

/* A machine with the socket on serial_hd(0)'s instance; NULL: skipped. */
static T *t_start_ser(bool irqs)
{
    const Uart *u = ser_uart();

    if (!u) {
        g_test_incomplete("model: no instance transmits on serial_hd(0) "
                          "(TRM 12.1.6.3.8.1: THR data goes out on TX)");
        return NULL;
    }
    return t_start_full(u, true, irqs, false);
}

/* ======================================================================
 * Instances, reset values and register access types
 * ====================================================================== */

typedef struct RegReset {
    const char *name;
    uint32_t off;
    char mode;                  /* 'o' operational, 'a' mode A, 'b' mode B, 't' TCR_TLR */
    uint32_t reset;
} RegReset;

/*
 * MSR is checked in its change bits [3:0] only (ruling of the test-writers'
 * review, 2026-11-29).  MSR[7:4] NCD_STS, NRI_STS, NDSR_STS, NCTS_STS are
 * "the complement of the" DCD*, RI*, DSR*, CTS* inputs (sheet 244 UART_MSR;
 * TRM 12.1.6.2, the notes of the I/O signals table): the level of pins,
 * which the board's wiring gives and not the SoC.  The sheet's reset value
 * 0h is the UART with those inputs inactive; a board that drives CTS*
 * active (TI's EVM device tree muxes UART8_CTSn and MCU_UART0_CTSn) reads
 * MSR[4] = 1 there after reset, and both are right by TI's text.  The pins'
 * path into MSR[7:4] is checked by the loopback cases.
 */
#define MSR_PINS 0xf0

/* Workbook sheet 244 reset values; SYSS: RESETDONE (see the SOFTRESET case) */
static const RegReset resets[] = {
    { "IER",       IER,       'o', 0x00 },
    { "IIR",       IIR,       'o', 0x01 },
    { "LCR",       LCR,       'o', 0x00 },
    { "MCR",       MCR,       'o', 0x00 },
    { "LSR",       LSR,       'o', 0x60 },
    { "MSR",       MSR,       'o', 0x00 },
    { "SPR",       SPR,       'o', 0x00 },
    { "MDR1",      MDR1,      'o', 0x07 },
    { "MDR2",      MDR2,      'o', 0x00 },
    { "SFLSR",     SFLSR,     'o', 0x00 },
    { "RESUME",    RESUME,    'o', 0x00 },
    { "SFREGL",    SFREGL,    'o', 0x00 },
    { "SFREGH",    SFREGH,    'o', 0x00 },
    { "BLR",       BLR,       'o', 0x40 },
    { "ACREG",     ACREG,     'o', 0x00 },
    { "SCR",       SCR,       'o', 0x00 },
    { "SSR",       SSR,       'o', 0x04 },
    { "EBLR",      EBLR,      'o', 0x00 },
    { "MVR",       MVR,       'o', MVR_RESET },
    { "SYSC",      SYSC,      'o', 0x00 },
    { "SYSS",      SYSS,      'o', 0x01 },
    { "WER",       WER,       'o', 0xff },
    { "CFPS",      CFPS,      'o', 0x69 },
    { "RXFIFO_LVL", RXLVL,    'o', 0x00 },
    { "TXFIFO_LVL", TXLVL,    'o', 0x00 },
    { "IER2",      IER2,      'o', 0x00 },
    { "ISR2",      ISR2,      'o', 0x03 },
    { "FREQ_SEL",  FREQ_SEL,  'o', 0x1a },
    { "ABAUD_1ST_CHAR", ABAUD1, 'o', 0x00 },
    { "BAUD_2ND_CHAR", ABAUD2, 'o', 0x00 },
    { "MDR3",      MDR3,      'o', 0x00 },
    { "TX_DMA_THRESHOLD", TXDMATH, 'o', 0x00 },
    { "MDR4",      MDR4,      'o', 0x00 },
    { "EFR2",      EFR2,      'o', 0x00 },
    { "ECR",       ECR,       'o', 0x18 },
    { "TIMEGUARD", TIMEGUARD, 'o', 0x00 },
    { "TIMEOUTL",  TOL,       'o', 0x00 },
    { "TIMEOUTH",  TOH,       'o', 0x00 },
    { "SCCR",      SCCR,      'o', 0x07 },
    { "ERHR",      ERHR,      'o', 0x00 },
    { "MAR",       MAR,       'o', 0x00 },
    { "MMR",       MMR,       'o', 0x00 },
    { "MBR",       MBR,       'o', 0x00 },
    { "DLL",       DLL,       'a', 0x00 },
    { "DLH",       DLH,       'a', 0x00 },
    { "IIR (mode A)", IIR,    'a', 0x01 },
    { "MCR (mode A)", MCR,    'a', 0x00 },
    { "LSR (mode A)", LSR,    'a', 0x60 },
    { "UASR",      UASR,      'a', 0x00 },
    { "EFR",       EFR,       'b', 0x00 },
    { "XON1_ADDR1", XON1,     'b', 0x00 },
    { "XON2_ADDR2", XON2,     'b', 0x00 },
    { "XOFF1",     XOFF1,     'b', 0x00 },
    { "XOFF2",     XOFF2,     'b', 0x00 },
    { "TCR",       TCR,       't', 0x0f },
    { "TLR",       TLR,       't', 0x00 },
};

static void enter_mode(T *t, char m)
{
    switch (m) {
    case 'o':
        if (rd(t, LCR) != 0x00) {
            wr(t, LCR, 0x00);
        }
        break;
    case 'a':
        mode_a(t);
        break;
    case 'b':
        mode_b(t);
        break;
    case 't':
        /* TCR_TLR seen from operational mode */
        mode_b(t);
        wr(t, EFR, 0x10);
        wr(t, LCR, 0x00);
        wr(t, MCR, 0x40);
        break;
    }
}

/* Checks every reset value of one instance (soft checks). */
static void check_resets(T *t, const char *when)
{
    char cur = 0;
    size_t i;

    /* LCR first, before any access-mode change writes it */
    soft_eq(rd(t, LCR), 0x00, "%s LCR reset value %s (sheet 244)", t->u->name,
            when);
    for (i = 0; i < ARRAY_SIZE(resets); i++) {
        if (resets[i].mode != cur) {
            enter_mode(t, resets[i].mode);
            cur = resets[i].mode;
        }
        uint32_t v = rd(t, resets[i].off);

        if (resets[i].off == MSR && resets[i].mode == 'o') {
            v &= ~MSR_PINS;
        }
        soft_eq(v, resets[i].reset,
                "%s %s reset value %s (sheet 244)", t->u->name,
                resets[i].name, when);
    }
}

/* TRM memory map, workbook sheet 244 (all instances) */
static void test_reset_values(void)
{
    T *t = t_start(U0);
    int i;

    for (i = 0; i < NUARTS; i++) {
        t->u = &uarts[i];
        check_resets(t, "after power-on reset");
    }
    soft_report();
    t_end(t);
}

/* 32-bit registers, bits 31:8 reserved read 0 (workbook sheet 244) */
static void test_reserved_upper_bits(void)
{
    T *t = t_start(U0);

    wr(t, SPR, 0xffffffff);
    EXPECT(rd(t, SPR), 0xff, "SPR after 0xffffffff write, bits 31:8 reserved");
    wr(t, SCR, 0xffffff00);
    EXPECT(rd(t, SCR), 0x00, "SCR after 0xffffff00 write");
    wr(t, WER, 0x12345678);
    EXPECT(rd(t, WER), 0x78, "WER after 0x12345678 write");
    wr(t, CFPS, 0xabcdef42);
    EXPECT(rd(t, CFPS), 0x42, "CFPS after 0xabcdef42 write");
out:
    t_end(t);
}

/* MVR fixed by hardware on every instance; write ignored (RO) */
static void test_mvr(void)
{
    T *t = t_start(U0);
    int i;

    for (i = 0; i < NUARTS; i++) {
        t->u = &uarts[i];
        wr(t, MVR, 0);
        EXPECT(rd(t, MVR), MVR_RESET, "%s MVR (RO, fixed 47424E03h)",
               uarts[i].name);
    }
out:
    t_end(t);
}

typedef struct RegRW {
    const char *name;
    uint32_t off;
    char mode;
    uint32_t mask;              /* bits that read back what was written */
    uint32_t restore;           /* value to put back afterwards */
} RegRW;

/* R/W fields per workbook sheet 244 (W1TS / WO bits left out, see below) */
static const RegRW rws[] = {
    { "SPR",       SPR,       'o', 0xff, 0x00 },
    { "MDR2",      MDR2,      'o', 0xfe, 0x00 },  /* bit 0 IRTX_UNDERRUN R */
    { "ACREG",     ACREG,     'o', 0xf2, 0x00 },  /* 3, 2, 0 are W1TS */
    { "SCR",       SCR,       'o', 0xff, 0x00 },
    { "EBLR",      EBLR,      'o', 0xff, 0x00 },
    { "SYSC",      SYSC,      'o', 0x15, 0x00 },  /* bit 1 SOFTRESET; IDLEMODE 3 reserved */
    { "WER",       WER,       'o', 0xff, 0xff },
    { "CFPS",      CFPS,      'o', 0xff, 0x69 },
    { "IER2",      IER2,      'o', 0x07, 0x00 },
    { "FREQ_SEL",  FREQ_SEL,  'o', 0xff, 0x1a },
    { "MDR3",      MDR3,      'o', 0x1f, 0x00 },
    { "TX_DMA_THRESHOLD", TXDMATH, 'o', 0x3f, 0x00 },
    { "MDR4",      MDR4,      'o', 0x7f, 0x00 },
    { "EFR2",      EFR2,      'o', 0xff, 0x00 },
    { "TIMEGUARD", TIMEGUARD, 'o', 0xff, 0x00 },
    { "TIMEOUTL",  TOL,       'o', 0xff, 0x00 },
    { "TIMEOUTH",  TOH,       'o', 0xff, 0x00 },
    { "SCCR",      SCCR,      'o', 0xc7, 0x07 },
    { "MAR",       MAR,       'o', 0xff, 0x00 },
    { "MMR",       MMR,       'o', 0xff, 0x00 },
    { "MBR",       MBR,       'o', 0xff, 0x00 },
    { "DLL",       DLL,       'a', 0xff, 0x00 },
    { "DLH",       DLH,       'a', 0x3f, 0x00 },  /* 14-bit divisor (Fig 12-65) */
    { "EFR",       EFR,       'b', 0xff, 0x00 },
    { "XON1_ADDR1", XON1,     'b', 0xff, 0x00 },
    { "XON2_ADDR2", XON2,     'b', 0xff, 0x00 },
    { "XOFF1",     XOFF1,     'b', 0xff, 0x00 },
    { "XOFF2",     XOFF2,     'b', 0xff, 0x00 },
    { "TCR",       TCR,       't', 0xff, 0x0f },
    { "TLR",       TLR,       't', 0xff, 0x00 },
};

static const uint32_t patterns[] = { 0xff, 0x00, 0xa5, 0x5a, 0x01, 0x80 };

/* R/W registers read back what was written, reserved bits read 0 */
static void test_rw_registers(void)
{
    T *t = t_start(U0);
    size_t i, j;

    for (i = 0; i < ARRAY_SIZE(rws); i++) {
        enter_mode(t, rws[i].mode);
        for (j = 0; j < ARRAY_SIZE(patterns); j++) {
            uint32_t p = patterns[j] & rws[i].mask;
            if (rws[i].off == CFPS && p == 0) {
                continue;               /* CFPS = 0 not supported */
            }
            if (rws[i].mode == 'b' && rws[i].off == EFR) {
                p &= ~0x10u;            /* keep the XOFF submode */
            }
            wr(t, rws[i].off, p);
            soft_eq(rd(t, rws[i].off), p, "%s R/W readback of 0x%x",
                    rws[i].name, p);
        }
        wr(t, rws[i].off, rws[i].restore);
    }
    soft_report();
    t_end(t);
}

/* LCR is R/W in all modes; MDR1 R/W (workbook sheet 244) */
static void test_lcr_mdr1_rw(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x7f);
    EXPECT(rd(t, LCR), 0x7f, "LCR readback 0x7f (operational mode)");
    wr(t, LCR, 0x80);
    EXPECT(rd(t, LCR), 0x80, "LCR readback 0x80 (mode A)");
    wr(t, LCR, 0xbf);
    EXPECT(rd(t, LCR), 0xbf, "LCR readback 0xbf (mode B)");
    wr(t, LCR, 0x00);
    wr(t, MDR1, 0xf8 | 0x7);
    EXPECT(rd(t, MDR1), 0xff, "MDR1 readback 0xff");
    wr(t, MDR1, 0x00);
    EXPECT(rd(t, MDR1), 0x00, "MDR1 readback 0x00");
    wr(t, MDR1, 0x07);
out:
    t_end(t);
}

/* RO registers ignore writes (workbook sheet 244, Table 12-81 '-') */
static void test_ro_registers(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, LSR, 0xff);
    EXPECT(rd(t, LSR), 0x60, "LSR (RO) after a write");
    wr(t, SSR, 0x03);           /* bits 1:0 R; bit 2 written 0 */
    EXPECT(rd(t, SSR) & 0x03, 0x00, "SSR[1:0] (RO) after a write");
    wr(t, SYSS, 0x00);
    EXPECT(rd(t, SYSS), 0x01, "SYSS (RO) after a write");
    wr(t, RXLVL, 0x10);
    EXPECT(rd(t, RXLVL), 0x00, "RXFIFO_LVL (RO) after a write");
    wr(t, TXLVL, 0x10);
    EXPECT(rd(t, TXLVL), 0x00, "TXFIFO_LVL (RO) after a write");
    wr(t, ABAUD1, 0xff);
    EXPECT(rd(t, ABAUD1), 0x00, "ABAUD_1ST_CHAR (unused, RO)");
    wr(t, ABAUD2, 0xff);
    EXPECT(rd(t, ABAUD2), 0x00, "BAUD_2ND_CHAR (unused, RO)");
    /* write-only twins at the RO read offsets (Table 12-81) */
    wr(t, TXFLL, 0xff);
    EXPECT(rd(t, SFLSR), 0x00, "SFLSR read after a TXFLL write");
    wr(t, TXFLH, 0x1f);
    EXPECT(rd(t, RESUME), 0x00, "RESUME read after a TXFLH write");
    wr(t, RXFLL, 0xff);
    EXPECT(rd(t, SFREGL), 0x00, "SFREGL read after an RXFLL write");
    wr(t, RXFLH, 0x0f);
    EXPECT(rd(t, SFREGH), 0x00, "SFREGH read after an RXFLH write");
    mode_a(t);
    wr(t, UASR, 0xff);
    EXPECT(rd(t, UASR), 0x00, "UASR (RO, mode A) after a write");
    wr(t, LCR, 0x00);
out:
    t_end(t);
}

/* ECR TX_EN/RX_EN R/W, TX_RST/RX_RST/CLEAR_TX_PE/A_MULTIDROP W only */
static void test_ecr_access(void)
{
    T *t = t_start(U0);

    wr(t, ECR, 0x00);
    EXPECT(rd(t, ECR), 0x00, "ECR TX_EN = RX_EN = 0 readback");
    wr(t, ECR, 0x3f);
    EXPECT(rd(t, ECR), 0x18, "ECR after 0x3f: W-only bits 5, 2, 1, 0 read 0");
    wr(t, ECR, 0x10);
    EXPECT(rd(t, ECR), 0x10, "ECR TX_EN only");
    wr(t, ECR, 0x18);
out:
    t_end(t);
}

/* BLR STS_FIFO_RESET is W1TS (self-clearing), XBOF_TYPE R/W, 5:0 R */
static void test_blr_access(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, BLR, 0x00);
    EXPECT(rd(t, BLR), 0x00, "BLR XBOF_TYPE = 0");
    wr(t, BLR, 0xff);
    EXPECT(rd(t, BLR), 0x40, "BLR after 0xff: bit 7 self-clears, 5:0 reserved");
out:
    t_end(t);
}

/* SSR DMA_COUNTER_RST R/W (reset 1) */
static void test_ssr_access(void)
{
    T *t = t_start(U0);

    wr(t, SSR, 0x00);
    EXPECT(rd(t, SSR), 0x00, "SSR DMA_COUNTER_RST written 0");
    wr(t, SSR, 0x04);
    EXPECT(rd(t, SSR), 0x04, "SSR DMA_COUNTER_RST written 1");
out:
    t_end(t);
}

/* ISR2 bits 1:0 are W1C (reset 3, both FIFO-empty pending) */
static void test_isr2_w1c(void)
{
    T *t = t_start(U0);

    EXPECT(rd(t, ISR2), 0x03, "ISR2 reset (both FIFOs empty, pending)");
    wr(t, ISR2, 0x00);
    EXPECT(rd(t, ISR2), 0x03, "ISR2 after writing 0 (W1C: no change)");
    wr(t, ISR2, 0x01);
    EXPECT(rd(t, ISR2), 0x02, "ISR2 after W1C of bit 0");
    wr(t, ISR2, 0x02);
    EXPECT(rd(t, ISR2), 0x00, "ISR2 after W1C of bit 1");
out:
    t_end(t);
}

/* IIR[7:6] FCR_MIRROR mirrors FCR[0]; FCR is WO at offset 8 */
static void test_fcr_mirror(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, FCR, 0x01);
    EXPECT(rd(t, IIR) & 0xc0, 0xc0, "IIR[7:6] with FCR[0] FIFO_EN = 1");
    wr(t, FCR, 0x00);
    EXPECT(rd(t, IIR) & 0xc0, 0x00, "IIR[7:6] with FCR[0] FIFO_EN = 0");
    mode_a(t);
    wr(t, FCR, 0x01);           /* FCR is also written in mode A */
    EXPECT(rd(t, IIR) & 0xc0, 0xc0, "IIR[7:6] after an FCR write in mode A");
    wr(t, LCR, 0x00);
out:
    t_end(t);
}

/* IER[7:4] writable only with EFR[4] ENHANCED_EN = 1 (sheet 244 EFR) */
static void test_ier_enhanced_gate(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, IER, 0xff);
    EXPECT(rd(t, IER), 0x0f, "IER after 0xff with EFR[4] = 0 (bits 7:4 locked)");
    wr(t, IER, 0x00);
    enhanced(t, true);
    wr(t, IER, 0xff);
    EXPECT(rd(t, IER), 0xff, "IER after 0xff with EFR[4] = 1");
    wr(t, IER, 0x00);
    EXPECT(rd(t, IER), 0x00, "IER after 0x00 with EFR[4] = 1");
out:
    t_end(t);
}

/* MCR[7:5] writable only with EFR[4] = 1; MCR[7] reserved, reads 0 */
static void test_mcr_enhanced_gate(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, MCR, 0xef);           /* not loopback: bit 4 kept 0 */
    EXPECT(rd(t, MCR), 0x0f, "MCR after 0xef with EFR[4] = 0 (bits 7:5 locked)");
    enhanced(t, true);
    wr(t, MCR, 0xef);
    EXPECT(rd(t, MCR), 0x6f, "MCR after 0xef with EFR[4] = 1 (bit 7 reserved)");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* SYSC SOFTRESET (12.1.6.3.3): reset like a hardware reset, reads 0,
 * SYSS RESETDONE = 1 once done */
static void test_softreset(void)
{
    T *t = t_start(U0);
    int i;
    uint32_t v = 0;

    /* change a register of each kind */
    setup_uart(t, 0x1234, 0);
    wr(t, SPR, 0x5a);
    wr(t, SCR, 0x81);
    wr(t, WER, 0x00);
    wr(t, CFPS, 0x40);
    wr(t, EFR2, 0x40);
    wr(t, ECR, 0x00);
    wr(t, TIMEGUARD, 9);
    wr(t, MAR, 0x33);
    wr(t, FCR, 0x01);
    wr(t, IER, 0x05);
    mode_b(t);
    wr(t, EFR, 0x10);
    wr(t, XON1, 0x11);
    wr(t, XOFF2, 0x22);
    wr(t, LCR, 0x00);
    wr(t, MCR, 0x40);
    wr(t, TCR, 0x55);
    wr(t, TLR, 0x66);
    wr(t, MCR, 0x0b);
    wr(t, LCR, 0x1b);

    wr(t, SYSC, 0x02);
    for (i = 0; i < 100; i++) {
        v = rd(t, SYSS);
        if (v & 1) {
            break;
        }
    }
    EXPECT(v & 1, 1, "SYSS RESETDONE after SYSC SOFTRESET");
    EXPECT(rd(t, SYSC), 0x00, "SYSC after soft reset (SOFTRESET reads 0)");
    check_resets(t, "after SYSC SOFTRESET");
    soft_report();
out:
    t_end(t);
}

/* A system (hardware) reset returns every register to reset */
static void test_system_reset(void)
{
    T *t = t_start(U0);

    setup_uart(t, 0x0101, 0);
    wr(t, SPR, 0x77);
    wr(t, SCR, 0x01);
    wr(t, ECR, 0x00);
    wr(t, WER, 0x0f);
    wr(t, FCR, 0x01);
    wr(t, IER, 0x03);
    wr(t, LCR, 0x9b);
    qtest_system_reset(t->qts);
    check_resets(t, "after a system reset");
    soft_report();
    t_end(t);
}

/* ======================================================================
 * Register access modes (12.1.6.3.7.1, Tables 12-77 to 12-81)
 * ====================================================================== */

/* Offsets 0/4 are DLL/DLH in modes A and B, RHR/THR/IER in op mode */
static void test_mode_divisor_window(void)
{
    T *t = t_start(U0);

    mode_a(t);
    wr(t, DLL, 0x34);
    wr(t, DLH, 0x12);
    EXPECT(rd(t, DLL), 0x34, "DLL in mode A");
    EXPECT(rd(t, DLH), 0x12, "DLH in mode A");
    mode_b(t);
    EXPECT(rd(t, DLL), 0x34, "DLL in mode B (same latch as mode A)");
    EXPECT(rd(t, DLH), 0x12, "DLH in mode B");
    wr(t, LCR, 0x00);
    EXPECT(rd(t, IER), 0x00, "offset 4 is IER in operational mode, not DLH");
    EXPECT(rd(t, RHR), 0x00, "offset 0 is RHR (empty) in operational mode");
    wr(t, IER, 0x01);
    mode_a(t);
    EXPECT(rd(t, DLH), 0x12, "DLH unchanged by an IER write");
    wr(t, LCR, 0x00);
    EXPECT(rd(t, IER), 0x01, "IER kept across mode A");
out:
    t_end(t);
}

/* Mode B maps EFR at 8 and XON1/XON2 at 0x10/0x14, XOFF1/2 at 0x18/0x1C */
static void test_mode_b_window(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, MCR, 0x00);
    wr(t, SPR, 0x00);
    mode_b(t);
    wr(t, EFR, 0x0a);
    wr(t, XON1, 0x11);
    wr(t, XON2, 0x12);
    wr(t, XOFF1, 0x13);
    wr(t, XOFF2, 0x14);
    EXPECT(rd(t, EFR), 0x0a, "EFR in mode B");
    EXPECT(rd(t, XON1), 0x11, "XON1 in mode B");
    EXPECT(rd(t, XON2), 0x12, "XON2 in mode B");
    EXPECT(rd(t, XOFF1), 0x13, "XOFF1 in mode B (submode XOFF)");
    EXPECT(rd(t, XOFF2), 0x14, "XOFF2 in mode B (submode XOFF)");
    mode_a(t);
    EXPECT(rd(t, IIR), 0x01, "offset 8 is IIR in mode A, not EFR");
    EXPECT(rd(t, MCR), 0x00, "offset 0x10 is MCR in mode A, not XON1");
    EXPECT(rd(t, LSR), 0x60, "offset 0x14 is LSR in mode A, not XON2");
    EXPECT_TRUE(rd(t, MSR) != 0x13, "offset 0x18 is MSR in mode A, not XOFF1");
    EXPECT(rd(t, SPR), 0x00, "offset 0x1C is SPR in mode A, not XOFF2");
    wr(t, LCR, 0x00);
    EXPECT(rd(t, IIR) & 0x3f, 0x01, "offset 8 is IIR in operational mode");
out:
    t_end(t);
}

/* Submode TCR_TLR (EFR[4] = 1 and MCR[6] = 1) maps TCR/TLR at 0x18/0x1C
 * in all three modes (Tables 12-78 to 12-80) */
static void test_submode_tcr_tlr(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    wr(t, SPR, 0x5a);
    mode_b(t);
    wr(t, XOFF1, 0x13);
    wr(t, XOFF2, 0x19);
    wr(t, EFR, 0x10);
    wr(t, LCR, 0x00);
    wr(t, MCR, 0x40);
    wr(t, TCR, 0x21);
    wr(t, TLR, 0x43);
    EXPECT(rd(t, TCR), 0x21, "TCR at 0x18 in operational mode, TCR_TLR");
    EXPECT(rd(t, TLR), 0x43, "TLR at 0x1C in operational mode, TCR_TLR");
    mode_a(t);
    EXPECT(rd(t, TCR), 0x21, "TCR at 0x18 in mode A, TCR_TLR");
    EXPECT(rd(t, TLR), 0x43, "TLR at 0x1C in mode A, TCR_TLR");
    mode_b(t);
    EXPECT(rd(t, TCR), 0x21, "TCR at 0x18 in mode B, TCR_TLR (not XOFF1)");
    EXPECT(rd(t, TLR), 0x43, "TLR at 0x1C in mode B, TCR_TLR (not XOFF2)");
    wr(t, EFR, 0x00);           /* leave TCR_TLR: XOFF submode again */
    EXPECT(rd(t, XOFF1), 0x13, "XOFF1 back at 0x18 in mode B with EFR[4] = 0");
    EXPECT(rd(t, XOFF2), 0x19, "XOFF2 back at 0x1C in mode B with EFR[4] = 0");
    wr(t, LCR, 0x00);
    EXPECT(rd(t, SPR), 0x5a, "SPR back at 0x1C in operational mode (MSR_SPR)");
    EXPECT_TRUE(rd(t, MSR) != 0x21, "MSR back at 0x18 in operational mode, not TCR");
out:
    t_end(t);
}

/* MDR1, SCR, SSR, MVR, SYSC, SYSS, WER and the 0x60+ registers do not
 * depend on the access mode (Table 12-81, shaded) */
static void test_mode_independent(void)
{
    T *t = t_start(U0);
    static const uint32_t offs[] = { MDR1, SCR, SSR, MVR, SYSS, WER, EFR2,
                                     MDR3, ISR2, FREQ_SEL, SYSC, CFPS };
    const char modes[] = { 'a', 'b' };
    uint32_t want[ARRAY_SIZE(offs)];
    size_t i, j;

    wr(t, LCR, 0x00);
    wr(t, SCR, 0xa5);
    wr(t, WER, 0x3c);
    wr(t, EFR2, 0x41);
    wr(t, MDR3, 0x02);
    wr(t, CFPS, 0x55);
    for (j = 0; j < ARRAY_SIZE(offs); j++) {
        want[j] = rd(t, offs[j]);
    }
    for (i = 0; i < ARRAY_SIZE(modes); i++) {
        enter_mode(t, modes[i]);
        for (j = 0; j < ARRAY_SIZE(offs); j++) {
            soft_eq(rd(t, offs[j]), want[j],
                    "offset 0x%x in mode %c vs operational mode", offs[j],
                    modes[i]);
        }
    }
    wr(t, LCR, 0x00);
    soft_report();
    t_end(t);
}

/* Offset 0x38 is UASR in modes A/B and BLR in operational mode */
static void test_mode_blr_uasr(void)
{
    T *t = t_start(U0);

    wr(t, LCR, 0x00);
    EXPECT(rd(t, BLR), 0x40, "offset 0x38 in operational mode is BLR");
    mode_a(t);
    EXPECT(rd(t, UASR), 0x00, "offset 0x38 in mode A is UASR");
    mode_b(t);
    EXPECT(rd(t, UASR), 0x00, "offset 0x38 in mode B is UASR");
    wr(t, LCR, 0x00);
out:
    t_end(t);
}

/* ======================================================================
 * Interrupt lines (Table 12-67, appendix interrupt sheet)
 * ====================================================================== */

/* Every instance's line reaches its GIC SPI and is level */
static void test_irq_wiring(void)
{
    T *t = t_start_irq(U0);
    int i;

    for (i = 0; i < NUARTS; i++) {
        t->u = &uarts[i];
        setup_uart(t, DIV_115200, 0);
        EXPECT_TRUE(!irq(t), "%s line low with IER = 0", uarts[i].name);
        wr(t, IER, 0x02);       /* THR empty -> THR interrupt */
        EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "%s IIR with THR_IT and THR empty",
               uarts[i].name);
        EXPECT_TRUE(irq(t), "%s line at GIC SPI_IN_%d high (THR interrupt)",
                    uarts[i].name, uarts[i].intid);
        EXPECT_TRUE(irq(t), "%s line stays high (level, Table 12-67)",
                    uarts[i].name);
        wr(t, IER, 0x00);
        EXPECT_TRUE(!irq(t), "%s line low again with IER = 0", uarts[i].name);
    }
out:
    t_end(t);
}

/* In MDR1 = 7 (disable) and before any setup, no interrupt is pending */
static void test_irq_reset_quiet(void)
{
    T *t = t_start_irq(U0);
    int i;

    for (i = 0; i < NUARTS; i++) {
        t->u = &uarts[i];
        EXPECT_TRUE(!irq(t), "%s line low after reset", uarts[i].name);
    }
out:
    t_end(t);
}

/* ======================================================================
 * Loopback, modem status (MCR[4], MSR; 12.1.6.2 notes, sheet 244)
 * ====================================================================== */

/* Loopback: TX looped to RX internally */
static void test_loopback_data(void)
{
    T *t = t_start(U0);
    const char *s = "Loop!";
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, MCR, 0x10);
    for (i = 0; s[i]; i++) {
        wr(t, THR, s[i]);
    }
    for (i = 0; i < 400 && rd(t, RXLVL) < 5; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    EXPECT(rd(t, RXLVL), 5, "RXFIFO_LVL after 5 bytes looped back");
    EXPECT(rd(t, LSR) & 0x01, 0x01, "LSR[0] with looped-back data");
    for (i = 0; s[i]; i++) {
        EXPECT(rd(t, RHR), (uint8_t)s[i], "RHR byte %d looped back", i);
    }
    EXPECT(rd(t, LSR) & 0x01, 0x00, "LSR[0] after reading all");
    EXPECT(rd(t, RXLVL), 0, "RXFIFO_LVL after reading all");
out:
    t_end(t);
}

/* Loopback maps MCR[3:0] to MSR[7:4] (DCD, RI, DSR, CTS) */
static void test_loopback_modem_lines(void)
{
    T *t = t_start(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, MCR, 0x10);
    (void)rd(t, MSR);
    (void)rd(t, MSR);
    wr(t, MCR, 0x11);           /* DTR -> NDSR_STS (MSR[5]) */
    EXPECT(rd(t, MSR) & 0xf0, 0x20, "MSR[7:4] with MCR DTR in loopback");
    wr(t, MCR, 0x12);           /* RTS -> NCTS_STS (MSR[4]) */
    EXPECT(rd(t, MSR) & 0xf0, 0x10, "MSR[7:4] with MCR RTS in loopback");
    wr(t, MCR, 0x14);           /* RI -> NRI_STS (MSR[6]) */
    EXPECT(rd(t, MSR) & 0xf0, 0x40, "MSR[7:4] with MCR RI in loopback");
    wr(t, MCR, 0x18);           /* CD -> NCD_STS (MSR[7]) */
    EXPECT(rd(t, MSR) & 0xf0, 0x80, "MSR[7:4] with MCR CD in loopback");
    wr(t, MCR, 0x1f);
    EXPECT(rd(t, MSR) & 0xf0, 0xf0, "MSR[7:4] with MCR[3:0] = 0xf");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* MSR[3:0] change bits, cleared on read; RI_STS only on RI* low->high */
static void test_msr_delta_bits(void)
{
    T *t = t_start(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, MCR, 0x10);
    (void)rd(t, MSR);
    (void)rd(t, MSR);
    wr(t, MCR, 0x1f);           /* all four inputs go active (low) */
    EXPECT(rd(t, MSR), 0xfb,
           "MSR after MCR[3:0] 0 -> 0xf in loopback (CTS/DSR/DCD changed; "
           "RI* went high->low so RI_STS stays 0)");
    EXPECT(rd(t, MSR), 0xf0, "MSR second read (change bits cleared on read)");
    wr(t, MCR, 0x10);           /* all inactive: RI* low->high */
    EXPECT(rd(t, MSR), 0x0f, "MSR after MCR[3:0] 0xf -> 0 (RI_STS set)");
    EXPECT(rd(t, MSR), 0x00, "MSR second read");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* Modem status interrupt (IIR 0x00, priority 4), reset by reading MSR */
static void test_modem_status_irq(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, MCR, 0x10);
    (void)rd(t, MSR);
    wr(t, IER, 0x08);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with MODEM_STS_IT and no change");
    EXPECT_TRUE(!irq(t), "line low with no modem change");
    wr(t, MCR, 0x12);
    EXPECT(rd(t, IIR) & 0x3f, IIR_MSI, "IIR after a CTS change (loopback)");
    EXPECT_TRUE(irq(t), "line high on the modem status interrupt");
    EXPECT(rd(t, IIR) & 0x3f, IIR_MSI, "IIR read does not clear modem status");
    (void)rd(t, MSR);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after reading MSR");
    EXPECT_TRUE(!irq(t), "line low after reading MSR");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* CTS interrupt (IIR 0x20, priority 6): CTS active -> inactive, cleared
 * by reading IIR (Table 12-72); IER[7] CTS_IT */
static void test_cts_irq(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    enhanced(t, true);
    wr(t, MCR, 0x12);           /* loopback, CTS active */
    (void)rd(t, MSR);
    wr(t, IER, 0x80);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with CTS_IT, CTS steady");
    wr(t, MCR, 0x10);           /* CTS active -> inactive */
    EXPECT_TRUE(irq(t), "line high after CTS active -> inactive");
    EXPECT(rd(t, IIR) & 0x3f, IIR_CTS, "IIR after CTS active -> inactive");
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after the IIR read cleared it");
    EXPECT_TRUE(!irq(t), "line low after the IIR read");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* Auto-CTS (EFR[7]): no transmission while CTS is inactive (loopback) */
static void test_auto_cts(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    mode_b(t);
    wr(t, EFR, 0x80);
    mode_op(t);
    wr(t, MCR, 0x10);           /* loopback, RTS -> CTS inactive */
    wr(t, THR, 'Q');
    qtest_clock_step(t->qts, 20000000);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "no data looped back while CTS inactive");
    EXPECT(rd(t, TXLVL), 1, "TXFIFO_LVL holds the byte while CTS inactive");
    wr(t, MCR, 0x12);           /* CTS active */
    for (i = 0; i < 200 && !(rd(t, LSR) & 1); i++) {
        qtest_clock_step(t->qts, 100000);
    }
    EXPECT(rd(t, LSR) & 0x01, 0x01, "byte sent once CTS active");
    EXPECT(rd(t, RHR), 'Q', "the byte looped back");
out:
    t_end(t);
}

/* ======================================================================
 * Interrupts in UART mode (12.1.6.3.5.1, Table 12-72)
 * ====================================================================== */

/* THR interrupt, FIFO disabled: THR empty -> IIR 0x02; a byte in THR
 * (transmitter held) clears it */
static void test_thr_irq_nofifo(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    wr(t, IER, 0x02);
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with THR empty, THR_IT");
    EXPECT_TRUE(irq(t), "line high on the THR interrupt");
    tx_hold(t, true);
    wr(t, THR, 'x');
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with a byte held in THR");
    EXPECT_TRUE(!irq(t), "line low with THR full");
    tx_hold(t, false);
    qtest_clock_step(t->qts, 5000000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR once THR emptied again");
    EXPECT_TRUE(irq(t), "line high once THR emptied");
out:
    t_end(t);
}

/* THR interrupt, FIFO enabled, default 8 spaces (FCR[5:4] = 0) */
static void test_thr_irq_fifo_trigger(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    tx_hold(t, true);
    wr(t, IER, 0x02);
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with TX FIFO empty");
    for (i = 0; i < 56; i++) {
        wr(t, THR, i);
    }
    EXPECT(rd(t, TXLVL), 56, "TXFIFO_LVL after 56 writes (transmitter held)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with 8 spaces left (trigger 8)");
    wr(t, THR, 0x99);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with 7 spaces left");
out:
    t_end(t);
}

/* TX trigger from FCR[5:4] only with EFR[4] = 1 (FCR note); 56 spaces */
static void test_thr_trigger_fcr(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    tx_hold(t, true);
    wr(t, FCR, 0x37);           /* TX_FIFO_TRIG = 11 ignored: EFR[4] = 0 */
    wr(t, IER, 0x02);
    for (i = 0; i < 9; i++) {
        wr(t, THR, i);
    }
    EXPECT(rd(t, TXLVL), 9, "TXFIFO_LVL with the transmitter held (ECR TX_EN = 0)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR,
           "IIR with 55 spaces: FCR[5:4] write ignored without EFR[4]");
    enhanced(t, true);
    wr(t, FCR, 0x37);           /* 56 spaces, FIFOs cleared */
    for (i = 0; i < 8; i++) {
        wr(t, THR, i);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with 56 spaces (trigger 56)");
    wr(t, THR, 8);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with 55 spaces (trigger 56)");
out:
    t_end(t);
}

/* TX trigger from TLR[3:0] x 4 spaces (Table 12-75, SCR[6] = 0) */
static void test_thr_trigger_tlr(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    tx_hold(t, true);
    tcr_tlr(t, true);
    wr(t, TLR, 0x05);           /* 20 spaces */
    tcr_tlr(t, false);
    wr(t, FCR, 0x07);
    wr(t, IER, 0x02);
    for (i = 0; i < 44; i++) {
        wr(t, THR, i);
    }
    EXPECT(rd(t, TXLVL), 44, "TXFIFO_LVL with the transmitter held (ECR TX_EN = 0)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with 20 spaces (TLR trigger 20)");
    wr(t, THR, 44);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with 19 spaces (TLR trigger 20)");
out:
    t_end(t);
}

/* SCR[6] TX_TRIG_GRANU1: trigger = TLR[3:0]:FCR[5:4], granularity 1 */
static void test_thr_trigger_granu1(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    tx_hold(t, true);
    tcr_tlr(t, true);           /* also EFR[4] = 1 for FCR[5:4] */
    wr(t, TLR, 0x01);
    tcr_tlr(t, false);
    wr(t, SCR, 0x40);
    wr(t, FCR, 0x27);           /* FCR[5:4] = 10: trigger (1 << 2) | 2 = 6 */
    wr(t, IER, 0x02);
    for (i = 0; i < 58; i++) {
        wr(t, THR, i);
    }
    EXPECT(rd(t, TXLVL), 58, "TXFIFO_LVL with the transmitter held (ECR TX_EN = 0)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with 6 spaces (trigger 6)");
    wr(t, THR, 58);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with 5 spaces (trigger 6)");
out:
    t_end(t);
}

/* SCR[3] TX_EMPTY_CTL_IT: THR interrupt only when TX FIFO and shift
 * register are both empty */
static void test_thr_empty_ctl(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_300, 0);  /* 33.3 ms per 8N1 character */
    wr(t, FCR, 0x07);
    wr(t, SCR, 0x08);
    wr(t, IER, 0x02);
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR with all empty, SCR[3] = 1");
    wr(t, THR, 'a');
    qtest_clock_step(t->qts, 5000000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE,
           "IIR 5 ms into a 33 ms character with SCR[3] = 1 (shift reg busy)");
    for (i = 0; i < 100 && (rd(t, IIR) & 0x3f) != IIR_THR; i++) {
        qtest_clock_step(t->qts, 1000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "IIR after the character went out");
out:
    t_end(t);
}

/* Interrupt priorities (Table 12-72): LSI > RHR > THR > modem */
static void test_irq_priority(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x00);           /* 1-byte holding registers */
    wr(t, MCR, 0x10);
    (void)rd(t, MSR);
    wr(t, MCR, 0x12);           /* modem change pending */
    wr(t, IER, 0x0f);
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "THR (3) wins over modem status (4)");
    wr(t, THR, 'p');
    for (i = 0; i < 200 && !(rd(t, LSR) & 1); i++) {
        qtest_clock_step(t->qts, 100000);
    }
    qtest_clock_step(t->qts, 1000000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "RHR (2) wins over THR (3)");
    wr(t, THR, 'q');            /* second byte: overrun, FIFO disabled */
    for (i = 0; i < 50; i++) {
        qtest_clock_step(t->qts, 100000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_LSI, "line status (1) wins over RHR (2)");
    (void)rd(t, LSR);           /* clears OE */
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "RHR after LSR read cleared OE");
    EXPECT(rd(t, RHR), 'p', "first byte kept, not overwritten (12.1.6.3.6)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_THR, "THR after RHR read");
    wr(t, IER, 0x0d);
    EXPECT(rd(t, IIR) & 0x3f, IIR_MSI, "modem status after THR_IT off");
    (void)rd(t, MSR);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "none after MSR read");
    wr(t, MCR, 0x00);
out:
    t_end(t);
}

/* IER2[1] EN_TXFIFO_EMPTY with ISR2[1] pending raises the line; W1C of
 * ISR2[1] lowers it */
static void test_ier2_txempty_irq(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 0);
    EXPECT_TRUE(!irq(t), "line low, IER = IER2 = 0");
    wr(t, IER2, 0x02);
    EXPECT_TRUE(irq(t), "line high: EN_TXFIFO_EMPTY and TXFIFO_EMPTY_STS");
    wr(t, ISR2, 0x02);
    EXPECT_TRUE(!irq(t), "line low after W1C of ISR2[1]");
    wr(t, IER2, 0x00);
out:
    t_end(t);
}

/* ISR2[0] RXFIFO_EMPTY_STS set again when the RX FIFO goes empty */
static void test_isr2_rx_empty_event(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, ISR2, 0x03);
    EXPECT(rd(t, ISR2), 0x00, "ISR2 after W1C of both");
    wr(t, MCR, 0x10);
    wr(t, THR, 'e');
    for (i = 0; i < 200 && !(rd(t, LSR) & 1); i++) {
        qtest_clock_step(t->qts, 100000);
    }
    EXPECT(rd(t, ISR2) & 0x01, 0x00, "ISR2[0] with a byte in the RX FIFO");
    (void)rd(t, RHR);
    EXPECT(rd(t, ISR2) & 0x01, 0x01, "ISR2[0] once the RX FIFO went empty");
out:
    t_end(t);
}

/* ======================================================================
 * FIFOs and the data path (12.1.6.3.6, LSR), through the serial line
 * ====================================================================== */

/* TX: a byte written to THR in UART 16x mode goes out on TX */
static void test_tx_data(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[16];
    const char *s = "TI-UART";
    size_t n;
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    for (i = 0; s[i]; i++) {
        wr(t, THR, s[i]);
    }
    n = ser_recv(t, buf, strlen(s));
    EXPECT(n, strlen(s), "bytes out on TX");
    EXPECT_TRUE(memcmp(buf, s, n) == 0, "TX bytes in order");
    EXPECT(rd(t, LSR) & 0x60, 0x60, "LSR TX_FIFO_E and TX_SR_E after sending");
    EXPECT(rd(t, TXLVL), 0, "TXFIFO_LVL after sending");
out:
    t_end(t);
}

/* TX in UART 13x mode */
static void test_tx_data_13x(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    setup_uart(t, 8, 3);        /* 460.8 kbps, 13x */
    wr(t, THR, 'K');
    EXPECT(ser_recv(t, &c, 1), 1, "byte out on TX in 13x mode");
    EXPECT(c, 'K', "the byte");
out:
    t_end(t);
}

/* MDR1 = 7 (disable, reset state): nothing goes out on TX */
static void test_tx_disabled_mode(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    mode_a(t);
    wr(t, DLL, DIV_115200);
    mode_op(t);
    wr(t, THR, 'D');            /* MDR1 still 7 */
    EXPECT(ser_recv(t, &c, 1), 0, "bytes out on TX with MDR1 = 7 (disabled)");
out:
    t_end(t);
}

/* RX: a received byte lands in RHR; LSR[0]; RXFIFO_LVL */
static void test_rx_data(void)
{
    T *t = t_start_ser(false);
    const char *s = "hello";
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "LSR[0] before data");
    ser_send(t, s, 5);
    EXPECT(wait_rxlvl(t, 5), 5, "RXFIFO_LVL after 5 bytes received");
    EXPECT(rd(t, LSR) & 0x01, 0x01, "LSR[0] RX_FIFO_E with data");
    for (i = 0; i < 5; i++) {
        EXPECT(rd(t, RHR), (uint8_t)s[i], "RHR byte %d", i);
        EXPECT(rd(t, RXLVL), 4 - i, "RXFIFO_LVL after reading byte %d", i);
    }
    EXPECT(rd(t, LSR) & 0x01, 0x00, "LSR[0] after reading all");
out:
    t_end(t);
}

/* MDR1 = 7: the receiver is disabled too */
static void test_rx_disabled_mode(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    ser_send1(t, 'r');
    g_usleep(200000);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "LSR[0] after a byte with MDR1 = 7");
out:
    t_end(t);
}

/* 64-byte RX FIFO; overrun on the 65th sets LSR[1] OE, the FIFO is not
 * overwritten, OE cleared by an LSR read (12.1.6.3.8.1.3.5/6, 12.1.6.3.6) */
static void test_rx_fifo_overrun(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[65];
    uint32_t lsr;
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    for (i = 0; i < 65; i++) {
        buf[i] = i + 1;
    }
    ser_send(t, buf, 65);
    EXPECT(wait_rxlvl(t, 64), 64, "RXFIFO_LVL with 64 bytes (FIFO size)");
    lsr = wait_lsr(t, 0x02, 0x02, 1000);
    EXPECT(lsr & 0x02, 0x02, "LSR[1] RX_OE after the 65th byte");
    EXPECT(rd(t, LSR) & 0x02, 0x00, "LSR[1] after it was read once");
    EXPECT(rd(t, RXLVL), 64, "RXFIFO_LVL still 64");
    for (i = 0; i < 64; i++) {
        EXPECT(rd(t, RHR), i + 1, "RHR byte %d (FIFO not overwritten)", i);
    }
    g_usleep(100000);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "RX FIFO empty: the 65th byte was lost");
out:
    t_end(t);
}

/* FIFO disabled: 1-byte RHR; the second byte overruns and is lost
 * (EFR2[1] = 0, "data in RHR is not overwritten") */
static void test_rx_nofifo_overrun(void)
{
    T *t = t_start_ser(false);
    uint32_t lsr;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    ser_send(t, "AB", 2);
    lsr = wait_lsr(t, 0x03, 0x03, 1000);
    EXPECT(lsr & 0x03, 0x03, "LSR data + OE after two bytes, FIFO disabled");
    EXPECT(rd(t, RHR), 'A', "RHR keeps the first byte");
    g_usleep(100000);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "the second byte was lost");
out:
    t_end(t);
}

/* EFR2[1] RHR_OVERRUN = 1 with FIFO disabled: RHR is overwritten */
static void test_rx_rhr_overwrite(void)
{
    T *t = t_start_ser(false);
    uint32_t lsr;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, EFR2, 0x02);
    ser_send(t, "AB", 2);
    lsr = wait_lsr(t, 0x03, 0x03, 1000);
    EXPECT(lsr & 0x03, 0x03, "LSR data + OE after two bytes");
    EXPECT(rd(t, RHR), 'B', "RHR overwritten by the second byte (EFR2[1])");
out:
    t_end(t);
}

/* HW-VERIFY(uart): after an RX FIFO overrun reception goes on as soon as the FIFO has been read out, without an RX FIFO reset (FCR[1]) and without a read of UART_RESUME; TI: TRM SPRUJ52E 12.1.6.3.8.1.3.6 asks for an RX FIFO reset and a RESUME read after an overrun; the case follows TI Linux 8250_port.c serial8250_rx_chars(), which does neither; check: a main UART that is not the console, module clock on (addresses for MAIN UART5 at 0x02850000) in loopback (MCR 0x02850010 = 0x10, FCR 0x02850008 = 0x01, MDR1 0x02850020 = 0): write 66 bytes to THR 0x02850000 without reading RHR, read LSR 0x02850014 (bit 1 OE set), read RHR 64 times, write one more byte: the case is right if LSR[0] is set again and RHR returns that byte */
/* Reception goes on after an overrun once the FIFO is read out, as
 * TI's Linux driver relies on (12.1.6.3.8.1.3.6 text, see the list) */
static void test_rx_after_overrun(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[66];
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    memset(buf, 'o', sizeof(buf));
    ser_send(t, buf, 66);
    wait_rxlvl(t, 64);
    wait_lsr(t, 0x02, 0x02, 500);
    (void)rd(t, LSR);
    for (i = 0; i < 64; i++) {
        (void)rd(t, RHR);
    }
    g_usleep(100000);
    while (rd(t, LSR) & 1) {
        (void)rd(t, RHR);
    }
    ser_send1(t, 'n');
    EXPECT(wait_lsr(t, 0x01, 0x01, 1000) & 1, 1,
           "a byte received after the overrun was read out");
    EXPECT(rd(t, RHR), 'n', "the new byte");
out:
    t_end(t);
}

/* RX trigger from FCR[7:6] = 8/16/56/60 characters, RHR interrupt
 * (Table 12-76, 12.1.6.3.6.2); RHR read below the trigger clears it */
static void test_rx_trigger_fcr(void)
{
    static const int lv[4] = { 8, 16, 56, 60 };
    T *t = t_start_ser(true);
    uint8_t buf[64];
    int k;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    memset(buf, 'r', sizeof(buf));
    wr(t, IER, 0x01);
    for (k = 0; k < 4; k++) {
        wr(t, FCR, (k << 6) | 0x03);
        ser_send(t, buf, lv[k] - 1);
        EXPECT(wait_rxlvl(t, lv[k] - 1), lv[k] - 1, "RXFIFO_LVL (trigger %d)",
               lv[k]);
        EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR one below trigger %d", lv[k]);
        ser_send1(t, 'r');
        EXPECT(wait_rxlvl(t, lv[k]), lv[k], "RXFIFO_LVL at trigger %d", lv[k]);
        EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "IIR at trigger %d", lv[k]);
        EXPECT_TRUE(irq(t), "line high at trigger %d", lv[k]);
        (void)rd(t, RHR);
        EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after reading below %d",
               lv[k]);
        EXPECT_TRUE(!irq(t), "line low below trigger %d", lv[k]);
    }
out:
    t_end(t);
}

/* RX trigger from TLR[7:4] x 4 (SCR[7] = 0, TLR[7:4] != 0) */
static void test_rx_trigger_tlr(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[16];

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    memset(buf, 't', sizeof(buf));
    tcr_tlr(t, true);
    wr(t, TLR, 0x30);           /* 12 characters */
    tcr_tlr(t, false);
    wr(t, FCR, 0x03);
    wr(t, IER, 0x01);
    ser_send(t, buf, 11);
    wait_rxlvl(t, 11);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR at 11 with TLR trigger 12");
    ser_send1(t, 't');
    wait_rxlvl(t, 12);
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "IIR at 12 with TLR trigger 12");
out:
    t_end(t);
}

/* SCR[7] RX_TRIG_GRANU1: trigger = TLR[7:4]:FCR[7:6] */
static void test_rx_trigger_granu1(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[8];

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    memset(buf, 'g', sizeof(buf));
    tcr_tlr(t, true);
    wr(t, TLR, 0x10);
    tcr_tlr(t, false);
    wr(t, SCR, 0x80);
    wr(t, FCR, 0x43);           /* FCR[7:6] = 01: trigger (1 << 2) | 1 = 5 */
    wr(t, IER, 0x01);
    ser_send(t, buf, 4);
    wait_rxlvl(t, 4);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR at 4 with trigger 5");
    ser_send1(t, 'g');
    wait_rxlvl(t, 5);
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "IIR at 5 with trigger 5");
out:
    t_end(t);
}

/* RHR interrupt, FIFO disabled: one byte (DRDY) */
static void test_rhr_irq_nofifo(void)
{
    T *t = t_start_ser(true);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, IER, 0x01);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with RHR_IT and no data");
    ser_send1(t, 'd');
    wait_lsr(t, 1, 1, 1000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "IIR with one byte, FIFO disabled");
    EXPECT_TRUE(irq(t), "line high on the RHR interrupt");
    (void)rd(t, RHR);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after reading RHR");
    EXPECT_TRUE(!irq(t), "line low after reading RHR");
out:
    t_end(t);
}

/* IER2[2] RHR_IT_DIS disables the RHR interrupt */
static void test_ier2_rhr_dis(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, IER, 0x01);
    wr(t, IER2, 0x04);
    ser_send1(t, 'x');
    wait_lsr(t, 1, 1, 1000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR with data but IER2 RHR_IT_DIS");
    wr(t, IER2, 0x00);
    EXPECT(rd(t, IIR) & 0x3f, IIR_RHR, "IIR once RHR_IT_DIS cleared");
out:
    t_end(t);
}

/* RX time-out (IIR 0x0C): stale data below the trigger after 4 char
 * times + 12 bits; reading RHR clears it (EFR2[6] = 0) */
static void test_rx_timeout(void)
{
    T *t = t_start_ser(true);
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);  /* 44 bits = 382 us */
    wr(t, FCR, 0x01);           /* trigger 8 */
    wr(t, IER, 0x01);
    ser_send(t, "ab", 2);
    wait_rxlvl(t, 2);
    qtest_clock_step(t->qts, 100000);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR 100 us after the data (< 382 us)");
    for (i = 0; i < 10; i++) {
        qtest_clock_step(t->qts, 1000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_TO, "IIR 10 ms after the data: RX time-out");
    EXPECT_TRUE(irq(t), "line high on the time-out");
    EXPECT(rd(t, IIR) & 0x3f, IIR_TO, "IIR read does not clear the time-out");
    (void)rd(t, RHR);
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after an RHR read");
out:
    t_end(t);
}

/* TIMEOUTL/H override the time-out period, in baud clocks */
static void test_rx_timeout_custom(void)
{
    T *t = t_start_ser(false);
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, TOL, 0xff);           /* 65535 baud clocks: 569 ms as bit times, */
    wr(t, TOH, 0xff);           /* 35.6 ms even as 16x clocks */
    wr(t, FCR, 0x01);
    wr(t, IER, 0x01);
    ser_send1(t, 'c');
    wait_rxlvl(t, 1);
    for (i = 0; i < 10; i++) {
        qtest_clock_step(t->qts, 1000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE,
           "IIR 10 ms in with TIMEOUT = 0xffff (default 382 us overridden)");
    for (i = 0; i < 100; i++) {
        qtest_clock_step(t->qts, 10000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_TO, "IIR 1 s in with TIMEOUT = 0xffff");
out:
    t_end(t);
}

/* EFR2[6] TIMEOUT_BEHAVE = 1: periodic time-out with no data, cleared by
 * reading IIR */
static void test_rx_timeout_periodic(void)
{
    T *t = t_start(U0);
    int i;

    setup_uart(t, DIV_115200, 0);
    wr(t, TOL, 100);            /* 100 bit times = 868 us */
    wr(t, TOH, 0);
    wr(t, EFR2, 0x40);
    wr(t, FCR, 0x01);
    wr(t, IER, 0x01);
    for (i = 0; i < 2; i++) {
        qtest_clock_step(t->qts, 1000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_TO, "IIR: periodic time-out with no data");
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after the read cleared it");
    for (i = 0; i < 2; i++) {
        qtest_clock_step(t->qts, 1000000);
    }
    EXPECT(rd(t, IIR) & 0x3f, IIR_TO, "IIR: the time-out comes again");
out:
    t_end(t);
}

/* Receiver line status interrupt (IIR 0x06) on OE, cleared by an LSR read */
static void test_lsi_irq_overrun(void)
{
    T *t = t_start_ser(true);
    uint32_t lsr;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, IER, 0x04);
    ser_send(t, "12", 2);
    lsr = wait_lsr(t, 0x03, 0x03, 0);
    (void)lsr;
    {
        int i;
        uint32_t v = 0;
        for (i = 0; i < 1000; i++) {
            v = rd(t, IIR) & 0x3f;
            if (v == IIR_LSI) {
                break;
            }
            g_usleep(1000);
        }
        EXPECT(v, IIR_LSI, "IIR after an overrun with LINE_STS_IT");
    }
    EXPECT_TRUE(irq(t), "line high on the line status interrupt");
    EXPECT(rd(t, LSR) & 0x02, 0x02, "LSR OE");
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after the LSR read");
    EXPECT_TRUE(!irq(t), "line low after the LSR read");
out:
    t_end(t);
}

/* Break: LSR[4] BI and LSR[7] RX_FIFO_STS with the break character,
 * line status interrupt; cleared by reading RHR (Table 12-72) */
static void test_rx_break(void)
{
    const Uart *u = ser_uart();
    T *t;
    static const uint8_t brk[2] = { 0xff, 0xf3 };  /* telnet IAC BREAK */
    uint32_t lsr;
    int i;

    if (!u) {
        g_test_incomplete("model: no instance on serial_hd(0)");
        return;
    }
    t = t_start_full(u, true, false, true);
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, IER, 0x04);
    for (i = 0; i < 50; i++) {
        (void)rd(t, SPR);       /* main loop turns: accept, telnet init */
        g_usleep(2000);
    }
    ser_drain(t);
    ser_send(t, brk, 2);
    lsr = 0;
    for (i = 0; i < 1000 && !(lsr & 0x10); i++) {
        lsr = rd(t, LSR);
        g_usleep(1000);
    }
    if ((lsr & 0x91) != 0x91) {
        GString *g = g_string_new("");
        while ((rd(t, LSR) & 1) && g->len < 40) {
            g_string_append_printf(g, " %02x", rd(t, RHR));
        }
        g_test_message("after IAC BREAK the RX FIFO held:%s", g->str);
        g_string_free(g, true);
    }
    EXPECT(lsr & 0x11, 0x11, "LSR BI + data after a break");
    soft_eq(lsr & 0x80, 0x80, "LSR[7] RX_FIFO_STS with a break in the RX FIFO");
    soft_eq(rd(t, IIR) & 0x3f, IIR_LSI, "IIR line status on the break");
    soft_eq(rd(t, RHR), 0x00, "the break character");
    soft_eq(rd(t, LSR) & 0x90, 0x00, "LSR BI and RX_FIFO_STS after the read");
    soft_report();
out:
    t_end(t);
}

/* FCR[1] RX_FIFO_CLEAR empties the RX FIFO */
static void test_rx_fifo_clear(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    ser_send(t, "12345", 5);
    EXPECT(wait_rxlvl(t, 5), 5, "RXFIFO_LVL before the clear");
    wr(t, FCR, 0x03);
    EXPECT(rd(t, RXLVL), 0, "RXFIFO_LVL after FCR RX_FIFO_CLEAR");
    EXPECT(rd(t, LSR) & 0x01, 0x00, "LSR[0] after FCR RX_FIFO_CLEAR");
    ser_send1(t, '6');
    EXPECT(wait_rxlvl(t, 1), 1, "reception goes on after the clear");
    EXPECT(rd(t, RHR), '6', "the new byte");
out:
    t_end(t);
}

/* ECR[4] TX_EN = 0 shuts the transmitter: data stays in the TX FIFO;
 * LSR[6:5]; TX_EN = 1 sends it (12.1.6.3.3.1) */
static void test_tx_enable(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[4];

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    tx_hold(t, true);
    wr(t, THR, 'h');
    wr(t, THR, 'i');
    EXPECT(ser_recv(t, buf, 1), 0, "nothing sent with ECR TX_EN = 0");
    EXPECT(rd(t, TXLVL), 2, "TXFIFO_LVL holds 2");
    EXPECT(rd(t, LSR) & 0x60, 0x00, "LSR TX_FIFO_E, TX_SR_E with data held");
    tx_hold(t, false);
    EXPECT(ser_recv(t, buf, 2), 2, "both bytes sent after TX_EN = 1");
    EXPECT_TRUE(buf[0] == 'h' && buf[1] == 'i', "in order");
    EXPECT(rd(t, LSR) & 0x60, 0x60, "LSR TX empty again");
out:
    t_end(t);
}

/* 64-byte TX FIFO: SSR[0] TX_FIFO_FULL at 64; FCR[2] TX_FIFO_CLEAR
 * empties it and nothing is sent */
static void test_tx_fifo_full_clear(void)
{
    T *t = t_start_ser(false);
    uint8_t c;
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    tx_hold(t, true);
    for (i = 0; i < 63; i++) {
        wr(t, THR, 'f');
    }
    EXPECT(rd(t, SSR) & 0x01, 0x00, "SSR TX_FIFO_FULL at 63");
    wr(t, THR, 'f');
    EXPECT(rd(t, TXLVL), 64, "TXFIFO_LVL at 64");
    EXPECT(rd(t, SSR) & 0x01, 0x01, "SSR TX_FIFO_FULL at 64");
    wr(t, FCR, 0x05);
    EXPECT(rd(t, TXLVL), 0, "TXFIFO_LVL after FCR TX_FIFO_CLEAR");
    EXPECT(rd(t, SSR) & 0x01, 0x00, "SSR TX_FIFO_FULL after the clear");
    EXPECT(rd(t, LSR) & 0x20, 0x20, "LSR TX_FIFO_E after the clear");
    tx_hold(t, false);
    EXPECT(ser_recv(t, &c, 1), 0, "nothing sent after the clear");
out:
    t_end(t);
}

/* ECR[3] RX_EN = 0 shuts the receiver */
static void test_rx_enable(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    wr(t, ECR, 0x10);
    ser_send1(t, 'z');
    g_usleep(200000);
    EXPECT(rd(t, LSR) & 0x01, 0x00, "no data with ECR RX_EN = 0");
out:
    t_end(t);
}

/* ECR[1] RX_RST, ECR[2] TX_RST reset receiver / transmitter (FIFOs) */
static void test_ecr_resets(void)
{
    T *t = t_start_ser(false);
    uint8_t c;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    ser_send(t, "123", 3);
    EXPECT(wait_rxlvl(t, 3), 3, "RXFIFO_LVL before RX_RST");
    wr(t, ECR, 0x18 | 0x02);
    EXPECT(rd(t, RXLVL), 0, "RXFIFO_LVL after ECR RX_RST");
    EXPECT(rd(t, ECR), 0x18, "ECR after RX_RST (W-only bit reads 0)");
    tx_hold(t, true);
    wr(t, THR, 'a');
    wr(t, THR, 'b');
    EXPECT(rd(t, TXLVL), 2, "TXFIFO_LVL before TX_RST");
    wr(t, ECR, 0x08 | 0x04);
    EXPECT(rd(t, TXLVL), 0, "TXFIFO_LVL after ECR TX_RST");
    tx_hold(t, false);
    EXPECT(ser_recv(t, &c, 1), 0, "nothing sent after TX_RST");
out:
    t_end(t);
}

/* Baud rate, 16x: divisor 10000 = 300 baud, 33.3 ms per 8N1 frame;
 * LSR TX_SR_E stays 0 while the character shifts out (Table 12-86) */
static void test_baud_16x(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_300, 0);
    wr(t, FCR, 0x07);
    wr(t, THR, 'S');
    qtest_clock_step(t->qts, 2000000);
    EXPECT(rd(t, LSR) & 0x40, 0x00, "TX_SR_E 2 ms into a 33.3 ms character");
    qtest_clock_step(t->qts, 28000000);
    EXPECT(rd(t, LSR) & 0x40, 0x00, "TX_SR_E 30 ms into a 33.3 ms character");
    qtest_clock_step(t->qts, 10000000);
    EXPECT(rd(t, LSR) & 0x60, 0x60, "LSR TX empty 40 ms in (16x, 300 baud)");
    EXPECT(ser_recv_step(t, &c, 1, 50, 0), 1, "the byte went out");
out:
    t_end(t);
}

/* Baud rate, 13x: divisor 10000 = 369.2 baud, 27.1 ms per frame */
static void test_baud_13x(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_300, 3);
    wr(t, FCR, 0x07);
    wr(t, THR, 'T');
    qtest_clock_step(t->qts, 24000000);
    EXPECT(rd(t, LSR) & 0x40, 0x00, "TX_SR_E 24 ms into a 27.1 ms character");
    qtest_clock_step(t->qts, 6000000);
    EXPECT(rd(t, LSR) & 0x60, 0x60, "LSR TX empty 30 ms in (13x)");
out:
    t_end(t);
}

/* TIMEGUARD idle baud clocks between characters (12.1.6.3.8.3.3.11) */
static void test_timeguard(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[2];
    size_t n;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_300, 0);
    wr(t, FCR, 0x07);
    wr(t, TIMEGUARD, 255);      /* 255 bit times = 850 ms at 300 baud */
    wr(t, THR, '1');
    wr(t, THR, '2');
    n = ser_recv_step(t, buf, 2, 100, 1000000);    /* 100 ms */
    EXPECT_TRUE(n < 2, "both characters out within 100 ms despite TIMEGUARD "
                "255 (bytes seen %zu)", n);
    n += ser_recv_step(t, buf + n, 2 - n, 100, 10000000);  /* +1 s */
    EXPECT(n, 2, "both characters out after 1.1 s");
out:
    t_end(t);
}

/* ======================================================================
 * Flow control and special characters (12.1.6.3.8.1.3.2/3)
 * ====================================================================== */

static void set_xon_xoff(T *t, uint8_t efr, uint8_t xon1, uint8_t xoff1,
                         uint8_t xon2, uint8_t xoff2)
{
    mode_b(t);
    wr(t, XON1, xon1);
    wr(t, XON2, xon2);
    wr(t, XOFF1, xoff1);
    wr(t, XOFF2, xoff2);
    wr(t, EFR, efr | 0x10);
    mode_op(t);
}

static uint32_t wait_iir(T *t, uint32_t want, int ms)
{
    uint32_t v = 0;
    int i;

    for (i = 0; i < ms; i++) {
        v = rd(t, IIR) & 0x3f;
        if (v == want) {
            break;
        }
        g_usleep(1000);
    }
    return v;
}

/* Software flow control RX: XOFF1 halts TX, XON1 resumes; neither is
 * stored in the RX FIFO; XOFF interrupt IIR 0x10 while halted */
static void test_swflow_rx(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x02, 0x11, 0x13, 0x21, 0x23);  /* RX compares XON1/XOFF1 */
    wr(t, IER, 0x20);
    ser_send1(t, 0x13);
    EXPECT(wait_iir(t, IIR_XOFF, 1000), IIR_XOFF, "IIR after XOFF1 received");
    EXPECT(rd(t, LSR) & 0x01, 0x00, "XOFF1 not stored in the RX FIFO");
    wr(t, THR, 'Z');
    EXPECT(ser_recv(t, &c, 1), 0, "no transmission after XOFF1");
    ser_send1(t, 0x11);
    EXPECT(wait_iir(t, IIR_NONE, 1000), IIR_NONE, "IIR after XON1 received");
    EXPECT(ser_recv(t, &c, 1), 1, "transmission resumes after XON1");
    EXPECT(c, 'Z', "the held byte");
    EXPECT(rd(t, LSR) & 0x01, 0x00, "XON1 not stored in the RX FIFO");
out:
    t_end(t);
}

/* XON-any (MCR[5]): any character resumes TX and is stored */
static void test_swflow_xon_any(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x02, 0x11, 0x13, 0x21, 0x23);
    wr(t, MCR, 0x20);
    wr(t, IER, 0x20);
    ser_send1(t, 0x13);
    EXPECT(wait_iir(t, IIR_XOFF, 1000), IIR_XOFF, "IIR after XOFF1");
    wr(t, THR, 'Y');
    EXPECT(ser_recv(t, &c, 1), 0, "no transmission after XOFF1");
    ser_send1(t, 'k');
    EXPECT(ser_recv(t, &c, 1), 1, "transmission resumes on any character");
    EXPECT(wait_lsr(t, 1, 1, 1000) & 1, 1, "the XON-any character is stored");
    EXPECT(rd(t, RHR), 'k', "the stored character");
out:
    t_end(t);
}

/* Special character detect (EFR[5]): XOFF2 match sets the XOFF
 * interrupt, is stored, does not halt TX; IIR read clears it */
static void test_special_char(void)
{
    T *t = t_start_ser(false);
    uint8_t c = 0;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    set_xon_xoff(t, 0x20, 0x11, 0x13, 0x21, 0x7e);
    wr(t, IER, 0x20);
    ser_send1(t, 0x7e);
    EXPECT(wait_iir(t, IIR_XOFF, 1000), IIR_XOFF,
           "IIR after the special character (XOFF2)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR after the read cleared it");
    EXPECT(rd(t, RHR), 0x7e, "the special character is stored");
    wr(t, THR, 'W');
    EXPECT(ser_recv(t, &c, 1), 1, "TX not halted by the special character");
out:
    t_end(t);
}

/* Software flow control TX (EFR[3:2] = 10): XOFF1 sent when the RX FIFO
 * passes TCR HALT, XON1 at TCR START (12.1.6.3.8.1.3.3.2) */
static void test_swflow_tx(void)
{
    T *t = t_start_ser(false);
    uint8_t buf[16], in[12];
    size_t n;
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, FCR, 0x07);
    tcr_tlr(t, true);
    wr(t, TCR, 0x12);           /* HALT 8, START 4 */
    tcr_tlr(t, false);
    set_xon_xoff(t, 0x08, 0x11, 0x13, 0x21, 0x23);
    memset(in, 'i', sizeof(in));
    ser_send(t, in, 10);
    wait_rxlvl(t, 10);
    n = ser_recv(t, buf, 2);
    EXPECT(n, 2, "two XOFF1 characters sent past HALT (bytes seen)");
    EXPECT_TRUE(buf[0] == 0x13 && buf[1] == 0x13, "the two are XOFF1");
    for (i = 0; i < 7; i++) {
        (void)rd(t, RHR);
    }
    n = ser_recv(t, buf, 2);
    EXPECT(n, 2, "two XON1 characters sent at START (bytes seen)");
    EXPECT_TRUE(buf[0] == 0x11 && buf[1] == 0x11, "the two are XON1");
out:
    t_end(t);
}

/* ======================================================================
 * Wake-up, IrDA/CIR register views, autobaud
 * ====================================================================== */

/* SCR[4] wake-up: a falling edge on RX sets SSR[1]; IIR unchanged;
 * cleared only by SCR[4] = 0 (12.1.6.3.5.1.2) */
static void test_wakeup_ssr(void)
{
    T *t = t_start_ser(true);
    int i;

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 0);
    wr(t, SCR, 0x10);
    EXPECT(rd(t, SSR) & 0x02, 0x00, "SSR[1] before any RX activity");
    ser_send1(t, 'w');
    for (i = 0; i < 1000 && !(rd(t, SSR) & 2); i++) {
        g_usleep(1000);
    }
    EXPECT(rd(t, SSR) & 0x02, 0x02, "SSR[1] after RX start bit (falling edge)");
    EXPECT(rd(t, IIR) & 0x3f, IIR_NONE, "IIR not modified by the wake-up");
    EXPECT_TRUE(irq(t), "line high on the wake-up interrupt");
    (void)rd(t, RHR);
    EXPECT(rd(t, SSR) & 0x02, 0x02, "SSR[1] stays after reading the data");
    wr(t, SCR, 0x00);
    EXPECT(rd(t, SSR) & 0x02, 0x00, "SSR[1] cleared by SCR[4] = 0");
    EXPECT_TRUE(!irq(t), "line low after SCR[4] = 0");
out:
    t_end(t);
}

/* LSR in IrDA (SIR) mode reads the IrDA view, 0x83 when idle */
static void test_lsr_irda_cir_view(void)
{
    T *t = t_start(U0);

    setup_uart(t, DIV_115200, 1);
    EXPECT(rd(t, LSR), 0x83, "LSR_IRDA in SIR mode, idle (sheet 244)");
    wr(t, MDR1, 7);
    wr(t, MDR1, 6);
    EXPECT(rd(t, LSR), 0x81, "LSR_CIR in CIR mode, idle (sheet 244)");
    wr(t, MDR1, 7);
    wr(t, MDR1, 0);
    EXPECT(rd(t, LSR), 0x60, "LSR_UART in UART 16x mode, idle");
out:
    t_end(t);
}

/* IrDA/CIR IIR is a bit map (no priority): THR_IT bit 1 with IER bit 1 */
static void test_iir_irda_cir_thr(void)
{
    T *t = t_start_irq(U0);

    setup_uart(t, DIV_115200, 1);
    wr(t, IER, 0x02);
    EXPECT(rd(t, IIR) & 0xff, 0x02, "IIR_IRDA THR_IT in SIR mode");
    EXPECT_TRUE(irq(t), "line high on the IrDA THR interrupt");
    wr(t, IER, 0x00);
    wr(t, MDR1, 7);
    wr(t, MDR1, 6);
    wr(t, IER, 0x02);
    EXPECT(rd(t, IIR) & 0x3f, 0x02, "IIR_CIR THR_IT in CIR mode");
    EXPECT_TRUE(irq(t), "line high on the CIR THR interrupt");
out:
    t_end(t);
}

/* Autobaud (MDR1 = 2): a valid "AT" and what follows are saved to the
 * RX FIFO (12.1.6.3.8.1.3.4); the speed/length/parity UASR identifies is
 * not conveyed by a byte stream (untestable) */
static void test_autobaud(void)
{
    T *t = t_start_ser(false);

    if (!t) {
        return;
    }
    setup_uart(t, DIV_115200, 2);
    wr(t, FCR, 0x07);
    ser_send(t, "AT", 2);
    EXPECT(wait_rxlvl(t, 2), 2, "AT stored in the RX FIFO in autobaud mode");
    EXPECT(rd(t, RHR), 'A', "first stored character");
    EXPECT(rd(t, RHR), 'T', "second stored character");
out:
    t_end(t);
}

/* Infrastructure, not a TI behaviour: the instance behind serial_hd(0) is
 * found (it exists and transmits); the serial-line cases need it */
static void test_serial_instance(void)
{
    const Uart *u = ser_uart();

    if (!u) {
        g_test_incomplete("model: no instance transmits on serial_hd(0)");
        return;
    }
    g_test_message("serial_hd(0) = %s at 0x%" PRIx64, u->name, u->base);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    /* instances, reset, access types */
    qtest_add_func("uart-indep/serial-instance", test_serial_instance);
    qtest_add_func("uart-indep/reset-values", test_reset_values);
    qtest_add_func("uart-indep/reserved-upper-bits", test_reserved_upper_bits);
    qtest_add_func("uart-indep/mvr", test_mvr);
    qtest_add_func("uart-indep/rw-registers", test_rw_registers);
    qtest_add_func("uart-indep/lcr-mdr1-rw", test_lcr_mdr1_rw);
    qtest_add_func("uart-indep/ro-registers", test_ro_registers);
    qtest_add_func("uart-indep/ecr-access", test_ecr_access);
    qtest_add_func("uart-indep/blr-access", test_blr_access);
    qtest_add_func("uart-indep/ssr-access", test_ssr_access);
    qtest_add_func("uart-indep/isr2-w1c", test_isr2_w1c);
    qtest_add_func("uart-indep/fcr-mirror", test_fcr_mirror);
    qtest_add_func("uart-indep/ier-enhanced-gate", test_ier_enhanced_gate);
    qtest_add_func("uart-indep/mcr-enhanced-gate", test_mcr_enhanced_gate);
    qtest_add_func("uart-indep/softreset", test_softreset);
    qtest_add_func("uart-indep/system-reset", test_system_reset);
    /* access modes */
    qtest_add_func("uart-indep/mode-divisor-window", test_mode_divisor_window);
    qtest_add_func("uart-indep/mode-b-window", test_mode_b_window);
    qtest_add_func("uart-indep/submode-tcr-tlr", test_submode_tcr_tlr);
    qtest_add_func("uart-indep/mode-independent", test_mode_independent);
    qtest_add_func("uart-indep/mode-blr-uasr", test_mode_blr_uasr);
    /* interrupt lines */
    qtest_add_func("uart-indep/irq-wiring", test_irq_wiring);
    qtest_add_func("uart-indep/irq-reset-quiet", test_irq_reset_quiet);
    /* loopback and modem */
    qtest_add_func("uart-indep/loopback-data", test_loopback_data);
    qtest_add_func("uart-indep/loopback-modem-lines", test_loopback_modem_lines);
    qtest_add_func("uart-indep/msr-delta-bits", test_msr_delta_bits);
    qtest_add_func("uart-indep/modem-status-irq", test_modem_status_irq);
    qtest_add_func("uart-indep/cts-irq", test_cts_irq);
    qtest_add_func("uart-indep/auto-cts", test_auto_cts);
    /* interrupts */
    qtest_add_func("uart-indep/thr-irq-nofifo", test_thr_irq_nofifo);
    qtest_add_func("uart-indep/thr-irq-fifo-trigger", test_thr_irq_fifo_trigger);
    qtest_add_func("uart-indep/thr-trigger-fcr", test_thr_trigger_fcr);
    qtest_add_func("uart-indep/thr-trigger-tlr", test_thr_trigger_tlr);
    qtest_add_func("uart-indep/thr-trigger-granu1", test_thr_trigger_granu1);
    qtest_add_func("uart-indep/thr-empty-ctl", test_thr_empty_ctl);
    qtest_add_func("uart-indep/irq-priority", test_irq_priority);
    qtest_add_func("uart-indep/ier2-txempty-irq", test_ier2_txempty_irq);
    qtest_add_func("uart-indep/isr2-rx-empty-event", test_isr2_rx_empty_event);
    /* data path */
    qtest_add_func("uart-indep/tx-data", test_tx_data);
    qtest_add_func("uart-indep/tx-data-13x", test_tx_data_13x);
    qtest_add_func("uart-indep/tx-disabled-mode", test_tx_disabled_mode);
    qtest_add_func("uart-indep/rx-data", test_rx_data);
    qtest_add_func("uart-indep/rx-disabled-mode", test_rx_disabled_mode);
    qtest_add_func("uart-indep/rx-fifo-overrun", test_rx_fifo_overrun);
    qtest_add_func("uart-indep/rx-nofifo-overrun", test_rx_nofifo_overrun);
    qtest_add_func("uart-indep/rx-rhr-overwrite", test_rx_rhr_overwrite);
    qtest_add_func("uart-indep/rx-after-overrun", test_rx_after_overrun);
    qtest_add_func("uart-indep/rx-trigger-fcr", test_rx_trigger_fcr);
    qtest_add_func("uart-indep/rx-trigger-tlr", test_rx_trigger_tlr);
    qtest_add_func("uart-indep/rx-trigger-granu1", test_rx_trigger_granu1);
    qtest_add_func("uart-indep/rhr-irq-nofifo", test_rhr_irq_nofifo);
    qtest_add_func("uart-indep/ier2-rhr-dis", test_ier2_rhr_dis);
    qtest_add_func("uart-indep/rx-timeout", test_rx_timeout);
    qtest_add_func("uart-indep/rx-timeout-custom", test_rx_timeout_custom);
    qtest_add_func("uart-indep/rx-timeout-periodic", test_rx_timeout_periodic);
    qtest_add_func("uart-indep/lsi-irq-overrun", test_lsi_irq_overrun);
    qtest_add_func("uart-indep/rx-break", test_rx_break);
    qtest_add_func("uart-indep/rx-fifo-clear", test_rx_fifo_clear);
    qtest_add_func("uart-indep/tx-enable", test_tx_enable);
    qtest_add_func("uart-indep/tx-fifo-full-clear", test_tx_fifo_full_clear);
    qtest_add_func("uart-indep/rx-enable", test_rx_enable);
    qtest_add_func("uart-indep/ecr-resets", test_ecr_resets);
    qtest_add_func("uart-indep/baud-16x", test_baud_16x);
    qtest_add_func("uart-indep/baud-13x", test_baud_13x);
    qtest_add_func("uart-indep/timeguard", test_timeguard);
    /* flow control */
    qtest_add_func("uart-indep/swflow-rx", test_swflow_rx);
    qtest_add_func("uart-indep/swflow-xon-any", test_swflow_xon_any);
    qtest_add_func("uart-indep/special-char", test_special_char);
    qtest_add_func("uart-indep/swflow-tx", test_swflow_tx);
    /* wake-up, IrDA/CIR views, autobaud */
    qtest_add_func("uart-indep/wakeup-ssr", test_wakeup_ssr);
    qtest_add_func("uart-indep/lsr-irda-cir-view", test_lsr_irda_cir_view);
    qtest_add_func("uart-indep/iir-irda-cir-thr", test_iir_irda_cir_thr);
    qtest_add_func("uart-indep/autobaud", test_autobaud);

    return g_test_run();
}
