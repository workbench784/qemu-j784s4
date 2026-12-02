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
    return g_test_run();
}
