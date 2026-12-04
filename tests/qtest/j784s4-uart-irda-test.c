/*
 * QTests for the J784S4 UARTs' IrDA and CIR registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TRM SPRUJ52E 12.1.6.3.8.3 (IrDA), 12.1.6.3.8.4 (CIR), the IrDA and CIR
 * interrupts (Tables 12-73, 12-74) and sheet 243_UART0 of TI's workbook
 * J784S4_Registers_Public_20250808: one test per register of the IR
 * function, on main_uart2 (not the console). There is no IR line: the
 * transmitter's frames take their time on the virtual clock and reach the
 * IrDA receiver through MCR[4] loopback only (model's reading, see the
 * HW-VERIFY lines in hw/char/ti-am64-uart.c).
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm"
#define UART2_PATH      "/machine/soc/main-uart[2]"
#define B               0x02820000ULL

enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, IER = 0x04, DLH = 0x04,
    IIR = 0x08, FCR = 0x08, EFR = 0x08, LCR = 0x0c, MCR = 0x10,
    LSR = 0x14, MDR1 = 0x20, MDR2 = 0x24, SFLSR = 0x28, TXFLL = 0x28,
    RESUME = 0x2c, TXFLH = 0x2c, SFREGL = 0x30, RXFLL = 0x30,
    SFREGH = 0x34, RXFLH = 0x34, BLR = 0x38, ACREG = 0x3c, EBLR = 0x48,
    RXFIFO_LVL = 0x64, TXFIFO_LVL = 0x68,
};

enum { SIR = 1, MIR = 4, FIR = 5, CIR = 6 };

/* One SIR byte at 115.2 kbps (DLH:DLL = 26, 16x, 10 bits): 86.666 us */
#define SIR_BYTE_NS     86666
/* One CIR byte (DLH:DLL = 26, 8 bits of 16 clocks): 69.333 us */
#define CIR_BYTE_NS     69333
#define STEP_LONG       (100 * 1000 * 1000)     /* 100 ms */

static void wb(QTestState *qts, unsigned off, uint8_t v)
{
    qtest_writel(qts, B + off, v);
}

static uint8_t rb(QTestState *qts, unsigned off)
{
    return qtest_readl(qts, B + off);
}

static void step(QTestState *qts, int64_t ns)
{
    qtest_clock_step(qts, ns);
}

/*
 * TI's sequence (Tables 12-107/12-108): MDR1 = 7, the divisor for 115.2
 * kbps, then the IR mode; FIFO on or off; MCR[4] loopback if asked.
 */
static QTestState *ir_up(unsigned mode, bool fifo, bool loop)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, UART2_PATH, "sysbus-irq");
    wb(qts, MDR1, 7);
    wb(qts, LCR, 0x80);
    wb(qts, DLL, 26);
    wb(qts, DLH, 0);
    wb(qts, LCR, 0x03);
    if (fifo) {
        wb(qts, FCR, 0x07);
    }
    if (loop) {
        wb(qts, MCR, 0x10);
    }
    wb(qts, MDR1, mode);
    return qts;
}

static void tx(QTestState *qts, const char *s)
{
    for (; *s; s++) {
        wb(qts, THR, *s);
    }
}

/* @n bytes that may hold 00h, which tx() cannot send */
static void txv(QTestState *qts, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        wb(qts, THR, b[i]);
    }
}

#define TXV(qts, ...) \
    txv(qts, (const uint8_t[]){ __VA_ARGS__ }, \
        sizeof((const uint8_t[]){ __VA_ARGS__ }))

/*
 * A frame of @n bytes longer than the FIFOs: ACREG[4] keeps the TX FIFO
 * running dry from being an underrun, RHR is read as the bytes come.
 * Returns the bytes read.
 */
static unsigned long_frame(QTestState *qts, unsigned n)
{
    unsigned got = 0;

    wb(qts, ACREG, 0x10);
    for (unsigned i = 0; i < n; i++) {
        wb(qts, THR, i);
        step(qts, 1000 * 1000);
        while (rb(qts, RXFIFO_LVL)) {
            g_assert_cmphex(rb(qts, RHR), ==, got & 0xff);
            got++;
        }
    }
    step(qts, STEP_LONG);
    while (rb(qts, RXFIFO_LVL)) {
        rb(qts, RHR);
        got++;
    }
    return got;
}

/*
 * SFLSR, SFREGL: the status FIFO (12.1.6.3.8.3.3.9). A looped-back frame
 * writes its length and error bits; SFREGL/SFREGH read the length without
 * moving the read pointer, SFLSR reads the errors and moves it.
 */
static void test_sflsr_sfregl(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    g_assert_cmphex(rb(qts, SFLSR), ==, 0);         /* empty */
    wb(qts, TXFLL, 3);
    tx(qts, "abc");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, SFREGL), ==, 3);
    g_assert_cmphex(rb(qts, SFREGL), ==, 3);        /* no pop */
    g_assert_cmphex(rb(qts, SFREGH), ==, 0);
    tx(qts, "de");
    step(qts, STEP_LONG);                           /* underrun: CRC */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x00);      /* pops "abc" */
    g_assert_cmphex(rb(qts, SFREGL), ==, 2);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x02);      /* CRC_ERROR */
    g_assert_cmphex(rb(qts, SFREGL), ==, 0);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 5);
    g_assert_cmphex(rb(qts, RHR), ==, 'a');
    /* BLR[7] STS_FIFO_RESET empties it */
    rb(qts, RESUME);
    wb(qts, FCR, 0x07);
    tx(qts, "fgh");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, SFREGL), ==, 3);
    wb(qts, BLR, 0xc0);
    g_assert_cmphex(rb(qts, BLR), ==, 0x40);
    g_assert_cmphex(rb(qts, SFREGL), ==, 0);
    g_assert_cmphex(rb(qts, LSR) & 0x02, ==, 0x02);
    qtest_quit(qts);
}

/* SFREGH: the length's bits [11:8], and TXFLH: the length's [12:8] */
static void test_sfregh_txflh(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, IER, 0x20);
    wb(qts, TXFLL, 0x04);
    wb(qts, TXFLH, 0x01);                           /* 260 bytes */
    g_assert_cmpuint(long_frame(qts, 259), ==, 259);
    g_assert_false(qtest_get_irq(qts, 0));          /* not closed yet */
    g_assert_cmphex(rb(qts, LSR) & 0x02, ==, 0x02);
    g_assert_cmpuint(long_frame(qts, 1), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));           /* TX status */
    g_assert_cmphex(rb(qts, IIR), ==, 0x20);
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);      /* no underrun */
    g_assert_cmphex(rb(qts, SFREGH), ==, 0x01);
    g_assert_cmphex(rb(qts, SFREGL), ==, 0x04);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0);
    qtest_quit(qts);
}

/* RXFLL, RXFLH: the maximum receive length (n + 3 in SIR) */
static void test_rxfll(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, IER, 0x40);
    wb(qts, RXFLL, 5);                              /* 2 data bytes */
    wb(qts, TXFLL, 4);
    tx(qts, "wxyz");
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);
    g_assert_true(qtest_get_irq(qts, 0));           /* line status */
    g_assert_cmphex(rb(qts, IIR), ==, 0x40);
    g_assert_cmphex(rb(qts, LSR) & 0x1c, ==, 0x10); /* FRAME_TOO_LONG */
    g_assert_cmphex(rb(qts, SFREGL), ==, 2);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x08);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

static void test_rxflh(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, RXFLL, 0x00);
    wb(qts, RXFLH, 0x01);                           /* 256: 253 data */
    wb(qts, TXFLL, 0x04);
    wb(qts, TXFLH, 0x01);
    g_assert_cmpuint(long_frame(qts, 260), ==, 253);
    g_assert_cmphex(rb(qts, SFREGH), ==, 0);
    g_assert_cmphex(rb(qts, SFREGL), ==, 253);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x08);
    qtest_quit(qts);
}

/*
 * TXFLL: the frame closes after TXFLH:TXFLL bytes (12.1.6.3.8.3.3.4),
 * TX status (IIR[5]) at its end; the TX FIFO running dry before is an
 * underrun (12.1.6.3.8.3.3.7).
 */
static void test_txfll(void)
{
    QTestState *qts = ir_up(SIR, true, false);

    wb(qts, IER, 0x20);
    wb(qts, TXFLL, 2);
    tx(qts, "ab");
    step(qts, SIR_BYTE_NS);
    g_assert_false(qtest_get_irq(qts, 0));
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);      /* success */
    g_assert_cmphex(rb(qts, IIR), ==, 0x20);        /* the read clears */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    g_assert_cmphex(rb(qts, LSR), ==, 0x83);
    qtest_quit(qts);
}

/*
 * RESUME and MDR2[0]: an underrun halts the transmitter; RESUME reads 0,
 * clears MDR2[0] and lets it go on (12.1.6.3.8.3.3.7, Table 12-73).
 */
static void test_resume(void)
{
    QTestState *qts = ir_up(SIR, true, false);

    wb(qts, IER, 0x20);
    wb(qts, TXFLL, 4);
    tx(qts, "ab");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 1);      /* IRTX_UNDERRUN */
    tx(qts, "cd");
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 2);   /* halted */
    g_assert_cmphex(rb(qts, RESUME), ==, 0);
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));          /* TX status cleared */
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 1);   /* going again */
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 0);
    /* RX overrun (FIFO off) halts the receiver until RESUME */
    qtest_quit(qts);

    qts = ir_up(SIR, false, true);
    wb(qts, IER, 0x08);
    wb(qts, TXFLL, 2);
    tx(qts, "pq");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);        /* RX_OE_IT */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x10);      /* OE_ERROR */
    g_assert_cmphex(rb(qts, RHR), ==, 'p');
    tx(qts, "rs");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, LSR) & 0x03, ==, 0x03); /* nothing received */
    g_assert_cmphex(rb(qts, RESUME), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    wb(qts, TXFLL, 1);
    tx(qts, "t");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, RHR), ==, 't');
    qtest_quit(qts);
}

/*
 * MDR2: [0] read-only (the underrun status), [2:1] the status FIFO
 * trigger (IIR[4]: 1, 4, 7, 8 entries), the rest stored.
 */
static void test_mdr2(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, MDR2, 0xff);
    g_assert_cmphex(rb(qts, MDR2), ==, 0xfe);
    wb(qts, MDR2, 0x02);                            /* 4 entries */
    wb(qts, IER, 0x10);
    wb(qts, TXFLL, 1);
    for (int i = 0; i < 4; i++) {
        g_assert_false(qtest_get_irq(qts, 0));
        tx(qts, "m");
        step(qts, STEP_LONG);
    }
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x10);        /* STS_FIFO_IT */
    rb(qts, SFLSR);
    g_assert_false(qtest_get_irq(qts, 0));
    wb(qts, MDR2, 0x00);                            /* 1 entry */
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * LSR_IRDA (reset 83h): THR_EMPTY, STS_FIFO_FULL, RX_LAST_BYTE (cleared
 * by one LSR read), the top frame's FRAME_TOO_LONG/ABORT/CRC,
 * STS_FIFO_E, RX_FIFO_E; IIR[2] the last byte at RHR.
 */
static void test_lsr_irda(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    g_assert_cmphex(rb(qts, LSR), ==, 0x83);
    wb(qts, IER, 0x04);
    wb(qts, TXFLL, 2);
    tx(qts, "uv");
    g_assert_cmphex(rb(qts, LSR) & 0x80, ==, 0x00);  /* "v" waits */
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, LSR), ==, 0x80);        /* data, status */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, RHR), ==, 'u');
    g_assert_true(qtest_get_irq(qts, 0));           /* last byte at RHR */
    g_assert_cmphex(rb(qts, IIR), ==, 0x04);
    g_assert_cmphex(rb(qts, LSR), ==, 0xa0);        /* RX_LAST_BYTE */
    g_assert_cmphex(rb(qts, LSR), ==, 0x80);        /* one read clears */
    g_assert_cmphex(rb(qts, RHR), ==, 'v');
    g_assert_false(qtest_get_irq(qts, 0));
    rb(qts, SFLSR);
    g_assert_cmphex(rb(qts, LSR), ==, 0x83);
    /* eight frames: STS_FIFO_FULL */
    wb(qts, TXFLL, 1);
    for (int i = 0; i < 8; i++) {
        tx(qts, "f");
        step(qts, STEP_LONG);
    }
    g_assert_cmphex(rb(qts, LSR) & 0x42, ==, 0x40);
    qtest_quit(qts);
}

/* LSR_CIR (reset 81h): THR_EMPTY and RX_FIFO_E; IIR_CIR[5] TX status */
static void test_lsr_cir(void)
{
    QTestState *qts = ir_up(CIR, true, false);

    g_assert_cmphex(rb(qts, LSR), ==, 0x81);
    wb(qts, IER, 0x20);
    tx(qts, "\x55\xaa");
    g_assert_cmphex(rb(qts, LSR), ==, 0x01);        /* 0xAA waits */
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, LSR), ==, 0x81);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x20);
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    g_assert_cmphex(rb(qts, LSR), ==, 0x81);        /* no RX_STOP */
    qtest_quit(qts);
}

/*
 * ACREG: [0] EOT tags the next byte as the frame's last (MDR1[7] = 1),
 * [1] abort, [2] SCTX_EN starts a stored frame (MDR1[5] = 1), [3]
 * SEND_SIP until the frame's end, [4] DIS_TX_UNDERRUN, [5] DIS_IR_RX.
 */
static void test_acreg(void)
{
    QTestState *qts = ir_up(SIR | 0x80, true, true);   /* EOT method */

    tx(qts, "xy");
    wb(qts, ACREG, 0x01);
    tx(qts, "z");
    g_assert_cmphex(rb(qts, ACREG) & 1, ==, 0);     /* cleared by THR */
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, SFREGL), ==, 3);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0);
    qtest_quit(qts);

    /* SCTX_EN */
    qts = ir_up(SIR | 0x20, true, false);
    wb(qts, TXFLL, 2);
    tx(qts, "st");
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 2);
    wb(qts, ACREG, 0x04);
    g_assert_cmphex(rb(qts, ACREG), ==, 0x00);      /* self-clearing */
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);
    qtest_quit(qts);

    /* abort: the frame ends with ABORT; the rest goes as a new frame */
    qts = ir_up(SIR, true, true);
    wb(qts, TXFLL, 10);
    tx(qts, "abc");
    wb(qts, ACREG, 0x02);
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, LSR) & 0x1c, ==, 0x08); /* ABORT */
    g_assert_cmphex(rb(qts, SFREGL), ==, 1);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x04);
    g_assert_cmphex(rb(qts, SFREGL), ==, 2);        /* "bc", underrun */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x02);
    qtest_quit(qts);

    /* DIS_IR_RX: nothing received; DIS_TX_UNDERRUN: the frame waits */
    qts = ir_up(SIR, true, true);
    wb(qts, ACREG, 0x30);
    wb(qts, TXFLL, 2);
    tx(qts, "k");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);
    tx(qts, "l");
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, LSR), ==, 0x83);        /* nothing received */
    g_assert_cmphex(rb(qts, ACREG), ==, 0x30);
    qtest_quit(qts);

    /* SEND_SIP (MIR): 1 until the end of the frame under way */
    qts = ir_up(MIR, true, false);
    wb(qts, ACREG, 0x08);
    g_assert_cmphex(rb(qts, ACREG), ==, 0x00);      /* idle: sent */
    wb(qts, TXFLL, 2);
    tx(qts, "ab");
    wb(qts, ACREG, 0x08);
    g_assert_cmphex(rb(qts, ACREG), ==, 0x08);
    step(qts, STEP_LONG);
    g_assert_cmphex(rb(qts, ACREG), ==, 0x00);
    qtest_quit(qts);
}

/*
 * IIR_IRDA[6] receiver line status (Table 12-73, 12.1.6.3.8.3.3.6): a
 * CRC, ABORT or frame-length (test_rxfll) error written into the status
 * FIFO raises it, enabled by IER[6]; it holds while such an entry is left
 * and goes once the status FIFO has been read until empty. An error-free
 * frame and an RX overrun entry (IIR[3]'s source) do not raise it.
 */
static void test_line_sts(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, IER, 0x40);
    wb(qts, TXFLL, 3);
    tx(qts, "abc");
    step(qts, STEP_LONG);
    g_assert_false(qtest_get_irq(qts, 0));          /* no error */
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    tx(qts, "de");
    step(qts, STEP_LONG);                           /* underrun: CRC */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x40);
    g_assert_cmphex(rb(qts, IIR), ==, 0x40);        /* an IIR read keeps it */
    g_assert_cmphex(rb(qts, LSR) & 0x1c, ==, 0x00); /* top: "abc" */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x00);
    g_assert_true(qtest_get_irq(qts, 0));           /* the CRC entry left */
    g_assert_cmphex(rb(qts, LSR) & 0x1c, ==, 0x04); /* CRC */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x02);
    g_assert_false(qtest_get_irq(qts, 0));          /* read until empty */
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    qtest_quit(qts);

    /* ABORT (then "bc" with CRC): IER[6] gates the line */
    qts = ir_up(SIR, true, true);
    wb(qts, TXFLL, 10);
    tx(qts, "abc");
    wb(qts, ACREG, 0x02);
    step(qts, STEP_LONG);
    g_assert_false(qtest_get_irq(qts, 0));          /* IER = 0 */
    wb(qts, IER, 0x40);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x40);
    g_assert_cmphex(rb(qts, LSR) & 0x1c, ==, 0x08); /* ABORT */
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x04);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x02);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);

    /* an overrun entry (OE) is IIR[3]'s, not a line status error */
    qts = ir_up(SIR, false, true);
    wb(qts, IER, 0x40);
    wb(qts, TXFLL, 2);
    tx(qts, "pq");
    step(qts, STEP_LONG);
    g_assert_false(qtest_get_irq(qts, 0));
    wb(qts, IER, 0x48);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0x10);      /* OE_ERROR */
    qtest_quit(qts);
}

/*
 * EBLR: in SIR the number of BOF + xBOFs before the frame (0 = 256),
 * which the frame's time shows: 1 byte + EBLR + 3 (CRC, EOF).
 */
static void test_eblr(void)
{
    QTestState *qts = ir_up(SIR, true, false);

    wb(qts, IER, 0x20);
    wb(qts, TXFLL, 1);
    wb(qts, EBLR, 1);
    tx(qts, "e");
    step(qts, 4 * SIR_BYTE_NS);
    g_assert_false(qtest_get_irq(qts, 0));
    step(qts, 2 * SIR_BYTE_NS);
    g_assert_true(qtest_get_irq(qts, 0));
    rb(qts, IIR);
    wb(qts, EBLR, 0);                               /* 1 BOF + 255 xBOF */
    tx(qts, "e");
    step(qts, 255 * SIR_BYTE_NS);
    g_assert_false(qtest_get_irq(qts, 0));
    step(qts, 10 * SIR_BYTE_NS);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * IR address checking (12.1.6.3.8.3.3.3): EFR[0] takes the frames for
 * XON1_ADDR1, EFR[1] those for XON2_ADDR2, both either; EFR[1:0] = 0
 * takes all. A frame for another device leaves no data, no status entry
 * and no EOF (model's reading: the first byte is the address).
 */
static void addr_frames(QTestState *qts, uint8_t efr, const char *want)
{
    static const char *const frames[] = { "Ax", "Bx", "Cx" };
    unsigned n = strlen(want);

    wb(qts, LCR, 0xbf);                             /* mode B */
    wb(qts, EFR, efr);
    wb(qts, 0x10, 'A');                             /* XON1_ADDR1 */
    wb(qts, 0x14, 'B');                             /* XON2_ADDR2 */
    wb(qts, LCR, 0x03);
    for (unsigned i = 0; i < 3; i++) {
        tx(qts, frames[i]);
        step(qts, STEP_LONG);
    }
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2 * n);
    for (unsigned i = 0; i < n; i++) {
        g_assert_cmphex(rb(qts, RHR), ==, want[i]);
        g_assert_cmphex(rb(qts, RHR), ==, 'x');
        g_assert_cmphex(rb(qts, SFREGL), ==, 2);
        g_assert_cmphex(rb(qts, SFLSR), ==, 0);
    }
    g_assert_cmphex(rb(qts, SFREGL), ==, 0);        /* nothing more */
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
}

static void test_addr_check(void)
{
    static const struct { uint8_t efr; const char *want; } c[] = {
        { 0x00, "ABC" }, { 0x01, "A" }, { 0x02, "B" }, { 0x03, "AB" },
    };
    QTestState *qts;

    for (unsigned i = 0; i < ARRAY_SIZE(c); i++) {
        qts = ir_up(SIR, true, true);

        wb(qts, TXFLL, 2);
        addr_frames(qts, c[i].efr, c[i].want);
        qtest_quit(qts);
    }

    /* a frame for another device raises no EOF (IIR[7]) */
    qts = ir_up(SIR, true, true);

    wb(qts, TXFLL, 2);
    wb(qts, IER, 0x80);
    wb(qts, LCR, 0xbf);
    wb(qts, EFR, 0x01);
    wb(qts, 0x10, 'A');
    wb(qts, LCR, 0x03);
    tx(qts, "Cx");
    step(qts, STEP_LONG);
    g_assert_false(qtest_get_irq(qts, 0));
    tx(qts, "Ax");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * IER_IRDA / IIR_IRDA (12.1.6.3.5.2.1, Table 12-73): each source has its
 * own enable bit and the IIR is a bit map of the pending ones. One SIR
 * frame of one byte, FIFO off, in loopback leaves RHR, THR, the last byte
 * at RHR, the status FIFO (one entry, trigger 1), TX status and EOF
 * pending, and no RX overrun or line status: each IER bit alone drives
 * the line for its own source only; IER = FFh shows the map, whose read
 * clears TX status and EOF.
 */
static void test_ier_irda_each(void)
{
    QTestState *qts = ir_up(SIR, false, true);
    static const uint8_t line[8] = { 1, 1, 1, 0, 1, 1, 0, 1 };

    wb(qts, TXFLL, 1);
    tx(qts, "q");
    step(qts, STEP_LONG);
    g_assert_false(qtest_get_irq(qts, 0));          /* IER = 0 */
    for (int i = 0; i < 8; i++) {
        wb(qts, IER, 1 << i);
        g_assert_cmpint(qtest_get_irq(qts, 0), ==, line[i]);
    }
    wb(qts, IER, 0x00);
    g_assert_false(qtest_get_irq(qts, 0));
    wb(qts, IER, 0xff);
    g_assert_cmphex(rb(qts, IIR), ==, 0xb7);
    g_assert_cmphex(rb(qts, IIR), ==, 0x17);        /* TX status, EOF read */
    wb(qts, IER, 0xa0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, RHR), ==, 'q');
    wb(qts, IER, 0x05);
    g_assert_false(qtest_get_irq(qts, 0));          /* RHR read */
    qtest_quit(qts);
}

/*
 * The CIR receiver (12.1.6.3.8.4.2.3, sheet 243_UART0 UART_EBLR,
 * UART_LSR_CIR, UART_IIR_CIR) in MCR[4] loopback: reception starts at a
 * 1 bit, each 8 bits from there go to the RX FIFO, EBLR consecutive 0
 * bits stop it with LSR[5] RX_STOP (one LSR read clears) and IIR[2]
 * RX_STOP_IT; the next 1 starts it again. CIR has no RHR (Table 12-85):
 * the characters are read in UART mode afterwards.
 */
static void test_cir_rx(void)
{
    QTestState *qts = ir_up(CIR, true, true);

    wb(qts, EBLR, 8);
    wb(qts, IER, 0x04);
    TXV(qts, 0x81, 0x00, 0x00);
    step(qts, CIR_BYTE_NS + 1000);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 1);   /* 81h */
    g_assert_false(qtest_get_irq(qts, 0));
    step(qts, CIR_BYTE_NS);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);   /* 00h: eight zeros */
    g_assert_true(qtest_get_irq(qts, 0));           /* RX_STOP_IT */
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);   /* stopped: 00h lost */
    g_assert_cmphex(rb(qts, LSR), ==, 0xa0);        /* RX_STOP, data */
    g_assert_cmphex(rb(qts, LSR), ==, 0x80);        /* one read clears */
    g_assert_cmphex(rb(qts, IIR), ==, 0x04);
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);        /* the read clears */
    g_assert_false(qtest_get_irq(qts, 0));
    /* 00h is not seen; 06h starts at its bit 1: 03h with the next 0 */
    TXV(qts, 0x00, 0x06, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 3);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x04);
    g_assert_cmphex(rb(qts, LSR), ==, 0xa0);
    /* IER[2] = 0: the stop shows in LSR only */
    wb(qts, IER, 0x00);
    TXV(qts, 0x01, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 4);   /* 01h, then stop */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, LSR), ==, 0xa0);
    wb(qts, MDR1, 0);                               /* UART 16x: RHR */
    g_assert_cmphex(rb(qts, RHR), ==, 0x81);
    g_assert_cmphex(rb(qts, RHR), ==, 0x00);
    g_assert_cmphex(rb(qts, RHR), ==, 0x03);
    g_assert_cmphex(rb(qts, RHR), ==, 0x01);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
    qtest_quit(qts);
}

/*
 * CIR reception off and on: ACREG[5] DIS_IR_RX keeps the receiver off;
 * EBLR = 0 never stops it (zeros are data); IIR_CIR[0] RHR_IT at the RX
 * trigger (8 with FCR = 07h); a character that finds the RX FIFO full is
 * lost with IIR_CIR[3] RX_OE_IT, which a RESUME read clears.
 */
static void test_cir_rx_ctl(void)
{
    QTestState *qts = ir_up(CIR, true, true);

    wb(qts, ACREG, 0x20);
    TXV(qts, 0xff, 0xff);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
    wb(qts, ACREG, 0x00);
    TXV(qts, 0xff, 0x00, 0x00, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 4);   /* EBLR = 0 */
    g_assert_cmphex(rb(qts, LSR), ==, 0x80);        /* no RX_STOP */
    wb(qts, IER, 0x01);
    g_assert_false(qtest_get_irq(qts, 0));          /* 4 < 8 */
    TXV(qts, 0x55, 0x55, 0x55, 0x55);
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x01);
    wb(qts, IER, 0x08);
    g_assert_false(qtest_get_irq(qts, 0));
    for (int n = 8; n < 66; n += 29) {
        for (int i = 0; i < 29; i++) {
            wb(qts, THR, 0x55);
        }
        step(qts, STEP_LONG);
    }
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 64);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);        /* not by IIR */
    rb(qts, RESUME);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    qtest_quit(qts);
}

/*
 * The IrDA interrupts (12.1.6.3.1, Table 12-73): eight sources, one bit
 * each in IIR_IRDA, no priority, several shown at once. A looped frame
 * of 8 bytes (the RX trigger) leaves RHR, THR, status FIFO, TX status
 * and EOF together; the IIR read clears TX status and EOF; the frame's
 * last byte at RHR raises IIR[2]; the SFLSR read drops the status FIFO
 * bit. CIR (Table 12-74): THR and TX status here, its receiver's
 * sources in `cir-rx`, `cir-rx-ctl`. RX overrun and line status:
 * `resume`, `line-sts`.
 */
static void test_ir_sources(void)
{
    QTestState *qts = ir_up(SIR, true, true);

    wb(qts, EBLR, 1);
    wb(qts, TXFLL, 8);
    wb(qts, IER, 0xff);
    tx(qts, "abcdefgh");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0xb3);
    g_assert_cmphex(rb(qts, IIR), ==, 0x13);
    for (unsigned i = 0; i < 7; i++) {
        g_assert_cmphex(rb(qts, RHR), ==, 'a' + i);
    }
    g_assert_cmphex(rb(qts, IIR), ==, 0x16);
    rb(qts, SFLSR);
    g_assert_cmphex(rb(qts, IIR), ==, 0x06);
    /* only the sources enabled in IER reach IIR and the line */
    wb(qts, IER, 0x00);
    g_assert_cmphex(rb(qts, IIR), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);

    qts = ir_up(CIR, true, true);
    wb(qts, IER, 0x22);                 /* THR, TX status */
    tx(qts, "ab");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x22);
    g_assert_cmphex(rb(qts, IIR), ==, 0x02);
    qtest_quit(qts);
}

/*
 * End of a DMA transfer in IrDA (12.1.6.3.6.4.3/4): the TX FIFO empties
 * (LSR_IRDA[7] THR_EMPTY, the TX DMA request up again) before the frame
 * ends, its CRC and stop flag still going out (no TX status in IIR yet);
 * the TX status interrupt marks the frame's end, and reception is
 * complete at the EOF interrupt.
 */
static void test_dma_end(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, UART2_PATH, "dma-req");
    wb(qts, MDR1, 7);
    wb(qts, LCR, 0x80);
    wb(qts, DLL, 26);
    wb(qts, DLH, 0);
    wb(qts, LCR, 0x03);
    wb(qts, FCR, 0x0f);                 /* FIFO, DMA mode 1 */
    wb(qts, MCR, 0x10);
    wb(qts, MDR1, SIR);
    wb(qts, EBLR, 1);
    wb(qts, TXFLL, 2);
    wb(qts, IER, 0xa0);
    g_assert_true(qtest_get_irq(qts, 0));       /* TX DMA request */
    tx(qts, "ab");
    /* first byte: 1 BOF + 1 byte; then the last: 1 byte + CRC, stop */
    step(qts, 3 * SIR_BYTE_NS + SIR_BYTE_NS / 2);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 0);
    g_assert_cmphex(rb(qts, LSR) & 0x80, ==, 0x80);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR) & 0xa0, ==, 0);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);
    g_assert_cmphex(rb(qts, IIR) & 0xa0, ==, 0xa0);
    qtest_quit(qts);
}

/*
 * SIR free format (12.1.6.3.8.3.4.3): MDR1 = 0 with MDR2[3] keeps the
 * UART frame and the UART mode interrupts (IIR 04h for received data,
 * FIFO off).
 */
static void test_sir_free(void)
{
    QTestState *qts = ir_up(0, false, true);

    wb(qts, MDR2, 0x08);
    g_assert_cmphex(rb(qts, MDR2), ==, 0x08);
    wb(qts, IER, 0x01);
    tx(qts, "Z");
    step(qts, STEP_LONG);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR) & 0x3f, ==, 0x04);
    g_assert_cmphex(rb(qts, RHR), ==, 'Z');
    qtest_quit(qts);
}

/*
 * IrDA ignores LCR[6:0] (12.1.6.3.7.2.2): with LCR = 40h (5 bits, BREAK
 * on) or 5Fh (8 bits, even parity, 2 stop bits, BREAK on) and MCR's
 * modem bits set, all 8 bits of each byte go round in loopback and no
 * break character joins them.
 */
static void test_lcr_mcr_unused(void)
{
    static const uint8_t lcr[] = { 0x40, 0x5f };

    for (unsigned i = 0; i < ARRAY_SIZE(lcr); i++) {
        QTestState *qts = ir_up(SIR, true, true);

        wb(qts, LCR, lcr[i]);
        wb(qts, MCR, 0x13);
        wb(qts, EBLR, 1);
        wb(qts, TXFLL, 2);
        tx(qts, "\xff\xa5");
        step(qts, STEP_LONG);
        g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);
        g_assert_cmphex(rb(qts, RHR), ==, 0xff);
        g_assert_cmphex(rb(qts, RHR), ==, 0xa5);
        g_assert_cmphex(rb(qts, SFREGL), ==, 2);
        qtest_quit(qts);
    }
}

/*
 * The IrDA and CIR functions do not use MCR (12.1.6.3.7.2.2,
 * 12.1.6.3.7.2.3): MCR[1] RTS and MCR[0] DTR, active (low pins) in a
 * UART mode, leave the RTS* and DTR* pins inactive (high) in SIR, MIR,
 * FIR and CIR, and apply again back in UART 16x; MCR keeps its value.
 */
static void test_mcr_pins_unused(void)
{
    /* DTR* is pinned out on MAIN UART0 only (TRM 12.1.6.1.1) */
    static const char *const pin[] = { "rts-n", "dtr-n" };
    static const char *const path[] = {
        UART2_PATH, "/machine/soc/main-uart[0]"
    };
    static const uint64_t base[] = { B, 0x02800000ULL };
    static const uint8_t bit[] = { 0x02, 0x01 };
    static const uint8_t ir[] = { SIR, MIR, FIR, CIR };

    for (unsigned i = 0; i < ARRAY_SIZE(pin); i++) {
        QTestState *qts = qtest_init(MACHINE_ARGS);

        qtest_irq_intercept_out_named(qts, path[i], pin[i]);
        qtest_writel(qts, base[i] + MDR1, 0);
        qtest_writel(qts, base[i] + MCR, bit[i]);
        g_assert_false(qtest_get_irq(qts, 0));      /* active */
        for (unsigned m = 0; m < ARRAY_SIZE(ir); m++) {
            qtest_writel(qts, base[i] + MDR1, ir[m]);
            g_assert_true(qtest_get_irq(qts, 0));   /* MCR unused */
            g_assert_cmphex(qtest_readl(qts, base[i] + MCR) & 0xff, ==,
                            bit[i]);
            qtest_writel(qts, base[i] + MDR1, 0);
            g_assert_false(qtest_get_irq(qts, 0));  /* UART: MCR again */
        }
        qtest_writel(qts, base[i] + MDR1, CIR);
        qtest_writel(qts, base[i] + MCR, 0x00);
        qtest_writel(qts, base[i] + MCR, bit[i]);   /* written in CIR */
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_writel(qts, base[i] + MDR1, 0);
        g_assert_false(qtest_get_irq(qts, 0));
        qtest_quit(qts);
    }
}

/*
 * CIR does not use the IrDA-only registers (12.1.6.3.7.2.3, Table
 * 12-85): of MDR1 only bits 3:0 apply (MDR1[5] SCT does not hold the TX
 * FIFO for SCTX_EN), the mode B XON1 address with EFR[0] checks nothing,
 * TXFLL and RXFLL set no frame length, no status FIFO entry is written
 * (SFREGL, SFLSR read 0) and BLR[7] changes nothing.
 */
static void test_cir_regs_unused(void)
{
    QTestState *qts = ir_up(CIR | 0x20, true, true);

    wb(qts, LCR, 0xbf);
    wb(qts, MCR, 0x41);                             /* XON1_ADDR1 */
    wb(qts, EFR, 0x11);                             /* address check */
    wb(qts, LCR, 0x03);
    wb(qts, TXFLL, 1);
    wb(qts, RXFLL, 4);
    wb(qts, EBLR, 8);
    wb(qts, BLR, 0x80);
    TXV(qts, 0x81, 0x00, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, TXFIFO_LVL), ==, 0);   /* sent without SCTX */
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);   /* 81h, 00h, then stop */
    g_assert_cmphex(rb(qts, SFREGL), ==, 0);
    g_assert_cmphex(rb(qts, SFLSR), ==, 0);
    g_assert_cmphex(rb(qts, MDR2) & 1, ==, 0);
    wb(qts, MDR1, 0);                               /* UART 16x: RHR */
    g_assert_cmphex(rb(qts, RHR), ==, 0x81);
    g_assert_cmphex(rb(qts, RHR), ==, 0x00);
    qtest_quit(qts);
}

/*
 * RESUME stays in CIR mode, read only (12.1.6.3.7.2.3, Table 12-85): a
 * character that finds the RX FIFO full halts the CIR receiver with
 * IIR_CIR[3] RX_OE_IT; an RX FIFO reset does not restart it, nor does a
 * write at RESUME's offset (TXFLH for writes); the RESUME read returns 0,
 * clears RX_OE_IT and reception starts again at the next 1.
 */
static void test_cir_resume(void)
{
    QTestState *qts = ir_up(CIR, true, true);

    wb(qts, IER, 0x08);
    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < 33; i++) {
            wb(qts, THR, 0x55);
        }
        step(qts, STEP_LONG);
    }
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 64);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);        /* RX_OE_IT */
    wb(qts, FCR, 0x07);                             /* RX FIFO reset */
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
    TXV(qts, 0xff, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);   /* still halted */
    wb(qts, RESUME, 0x00);                          /* TXFLH, no resume */
    TXV(qts, 0xff, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x08);
    g_assert_cmphex(rb(qts, RESUME), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rb(qts, IIR), ==, 0x00);
    TXV(qts, 0xff, 0x00);
    step(qts, STEP_LONG);
    g_assert_cmpuint(rb(qts, RXFIFO_LVL), ==, 2);   /* receiving again */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-uart-irda/sflsr-sfregl", test_sflsr_sfregl);
    qtest_add_func("/j784s4-uart-irda/sfregh-txflh", test_sfregh_txflh);
    qtest_add_func("/j784s4-uart-irda/rxfll", test_rxfll);
    qtest_add_func("/j784s4-uart-irda/rxflh", test_rxflh);
    qtest_add_func("/j784s4-uart-irda/txfll", test_txfll);
    qtest_add_func("/j784s4-uart-irda/resume", test_resume);
    qtest_add_func("/j784s4-uart-irda/mdr2", test_mdr2);
    qtest_add_func("/j784s4-uart-irda/lsr-irda", test_lsr_irda);
    qtest_add_func("/j784s4-uart-irda/lsr-cir", test_lsr_cir);
    qtest_add_func("/j784s4-uart-irda/acreg", test_acreg);
    qtest_add_func("/j784s4-uart-irda/eblr", test_eblr);
    qtest_add_func("/j784s4-uart-irda/line-sts", test_line_sts);
    qtest_add_func("/j784s4-uart-irda/addr-check", test_addr_check);
    qtest_add_func("/j784s4-uart-irda/ier-irda-each", test_ier_irda_each);
    qtest_add_func("/j784s4-uart-irda/cir-rx", test_cir_rx);
    qtest_add_func("/j784s4-uart-irda/cir-rx-ctl", test_cir_rx_ctl);
    qtest_add_func("/j784s4-uart-irda/ir-sources", test_ir_sources);
    qtest_add_func("/j784s4-uart-irda/dma-end", test_dma_end);
    qtest_add_func("/j784s4-uart-irda/sir-free", test_sir_free);
    qtest_add_func("/j784s4-uart-irda/lcr-mcr-unused", test_lcr_mcr_unused);
    qtest_add_func("/j784s4-uart-irda/mcr-pins-unused",
                   test_mcr_pins_unused);
    qtest_add_func("/j784s4-uart-irda/cir-regs-unused",
                   test_cir_regs_unused);
    qtest_add_func("/j784s4-uart-irda/cir-resume", test_cir_resume);
    return g_test_run();
}
