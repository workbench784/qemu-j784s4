/*
 * QTest of J784S4 I2C controller behaviours (ti-k3-i2c) that the other
 * I2C tests do not assert hard on every instance: the interrupt output
 * and its routes, and the system-test status bits. Expectations from TI's
 * documents only: TRM SPRUJ52E 12.1.3.1.3 Table 12-14 (one level
 * interrupt, I2C_POINTRPEND), 12.1.3.3.9 (system test mode), register
 * workbook J784S4_Registers_Public_20250808 sheet 131 (I2C0), appendix
 * J784S4_Appendix_Public_20250628 sheet 002 (interrupt outputs).
 *
 * The doc-* cases (TRM 12.1.3)
 * run WKUP_I2C0 against the j784s4-evm's board ID EEPROM (0x50;
 * nothing answers at 0x51) with the bus timing off: START and STOP only
 * as a controller (12.1.3.2.2.3; sheet 131 I2C_CON STT/STP "[master mode
 * only]"), the NACK and ARDY events and their interrupt (12.1.3.3.5
 * Table 12-20), the I2C_CON values of Figures 12-19/12-20 written in one
 * go with I2C_EN, a transfer in two phases (STT, then STP) and the state
 * after its STOP (Figures 12-19/12-20), the TX FIFO kept after a NACK and
 * emptied by TXFIFO_CLR (note under Figure 12-19), and the interrupt in
 * loop-back test mode (12.1.3.3.9 Table 12-21). From the round-14 rows
 * (TRM 12.1.3): RRDY coming again once the RX
 * FIFO refills to its threshold after the host read a threshold's worth
 * (12.1.3.3.7.1; this one case with the bus timing on), and XRDY taken
 * off the line by XRDY_IE in I2C_IRQENABLE_CLR (12.1.3.3.7.1). From the
 * round-15 rows (TRM 12.1.3): BF at the STOP and
 * its interrupt (Table 12-20), BB with no enable and no interrupt (Table
 * 12-20, sheet 131 I2C_IRQENABLE_SET bit 12 reserved) and read in
 * I2C_IRQSTATUS (Figures 12-21/12-22), the first way to
 * serve the FIFO interrupts, one byte per request (12.1.3.3.7.1), and the
 * host reading RXSTAT bytes at RDR (12.1.3.3.7.3).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

/*
 * The ten instances (sheet 131) and their I2Cn_POINTRPEND_OUT_0
 * destinations (appendix 002): COMPUTE_CLUSTER0_GIC500SS SPI_IN_n,
 * R5FSS0_CORE0 INTR_IN_n (the MAIN R5F cores) and MCU_R5FSS0_CORE0
 * INTR_IN_n (MCU_I2C0/1 and WKUP_I2C0 only; -1: no route).
 */
static const struct {
    const char *name;
    uint64_t base;
    int gic_spi_in;
    int main_r5;
    int mcu_r5;
} i2c[] = {
    { "I2C0",      0x02000000, 232, 150, -1 },
    { "I2C1",      0x02010000, 233, 151, -1 },
    { "I2C2",      0x02020000, 234, 256, -1 },
    { "I2C3",      0x02030000, 235, 257, -1 },
    { "I2C4",      0x02040000, 236, 258, -1 },
    { "I2C5",      0x02050000, 237, 259, -1 },
    { "I2C6",      0x02060000, 238, 260, -1 },
    { "MCU_I2C0",  0x40b00000, 884, 462, 23 },
    { "MCU_I2C1",  0x40b10000, 885, 463, 18 },
    { "WKUP_I2C0", 0x42120000, 928, 486, 96 },
};
#define NI2C ((int)ARRAY_SIZE(i2c))

/* sheet 131 */
#define SYSC            0x10
#define IRQSTATUS_RAW   0x24
#define IRQSTATUS       0x28
#define IRQENABLE_SET   0x2c
#define IRQENABLE_CLR   0x30
#define BUF             0x94
#define CNT             0x98
#define DATA            0x9c
#define CON             0xa4
#define SA              0xac
#define PSC             0xb0
#define SCLL            0xb4
#define SCLH            0xb8
#define SYSTEST         0xbc
#define BUFSTAT         0xc0

#define ST_NACK         (1u << 1)
#define ST_ARDY         (1u << 2)
#define ST_RRDY         (1u << 3)
#define ST_XRDY         (1u << 4)
#define ST_AERR         (1u << 7)
#define ST_BF           (1u << 8)
#define ST_XUDF         (1u << 10)
#define ST_ROVR         (1u << 11)
#define ST_BB           (1u << 12)
#define ST_RDR          (1u << 13)
#define ST_SSB_BITS     (ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY | \
                         ST_NACK)
#define SYSC_SRST       (1u << 1)
#define BUF_TXFIFO_CLR  (1u << 6)
#define BUF_RXFIFO_CLR  (1u << 14)
#define CON_EN          (1u << 15)
#define CON_MST         (1u << 10)
#define CON_TRX         (1u << 9)
#define CON_STP         (1u << 1)
#define CON_STT         (1u << 0)
#define STST_EN         (1u << 15)
#define STST_TMODE3     (3u << 12)
#define STST_SSB        (1u << 11)
#define STST_FUNC_LINES 0x01e0  /* SCL_I/O_FUNC, SDA_I/O_FUNC (bits 8:5) */
#define STST_SCL_SDA_O  0x0005  /* SCL_O, SDA_O */

/* The GIC's qtest input n is SPI_IN_(n + 32) (SPI_IN_n is INTID n). */
#define GIC_IN(i)       (i2c[i].gic_spi_in - 32)

typedef enum { DST_GIC, DST_MAIN_R5, DST_MCU_R5 } Dst;

static int dst_in(Dst d, int i)
{
    switch (d) {
    case DST_GIC:
        return GIC_IN(i);
    case DST_MAIN_R5:
        return i2c[i].main_r5;
    default:
        return i2c[i].mcu_r5;
    }
}

/*
 * I2C_POINTRPEND is a level (Table 12-14): high while an enabled event is
 * pending, low once it is cleared or masked; each instance reaches its
 * own inputs at every destination of appendix 002 and no other's. The
 * event is made by SSB in system test mode (12.1.3.3.9). One QEMU per
 * destination (qtest intercepts the inputs of one device).
 */
static void irq_route(const char *machine, const char *dev, Dst d)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm%s", machine);

    qtest_irq_intercept_in(qts, dev);
    for (int i = 0; i < NI2C; i++) {
        uint64_t b = i2c[i].base;

        for (int j = 0; j < NI2C; j++) {
            if (dst_in(d, j) >= 0) {
                g_assert_false(qtest_get_irq(qts, dst_in(d, j)));
            }
        }
        qtest_writew(qts, b + CON, CON_EN);
        qtest_writew(qts, b + SYSTEST, STST_EN | STST_SSB);
        qtest_writew(qts, b + SYSTEST, 0);
        /* pending but not enabled: low */
        if (dst_in(d, i) >= 0) {
            g_assert_false(qtest_get_irq(qts, dst_in(d, i)));
        }
        qtest_writew(qts, b + IRQENABLE_SET, ST_ARDY);
        for (int j = 0; j < NI2C; j++) {
            if (dst_in(d, j) >= 0) {
                g_assert_cmpint(qtest_get_irq(qts, dst_in(d, j)), ==,
                                j == i);
            }
        }
        /* a level: still high after another read, low once masked */
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS), ==, ST_ARDY);
        if (dst_in(d, i) >= 0) {
            g_assert_true(qtest_get_irq(qts, dst_in(d, i)));
            qtest_writew(qts, b + IRQENABLE_CLR, ST_ARDY);
            g_assert_false(qtest_get_irq(qts, dst_in(d, i)));
            qtest_writew(qts, b + IRQENABLE_SET, ST_ARDY);
            g_assert_true(qtest_get_irq(qts, dst_in(d, i)));
            /* cleared (W1C): low */
            qtest_writew(qts, b + IRQSTATUS, ST_ARDY);
            g_assert_false(qtest_get_irq(qts, dst_in(d, i)));
        }
        qtest_writew(qts, b + IRQENABLE_CLR, 0xffff);
        qtest_writew(qts, b + IRQSTATUS, 0xffff);
        qtest_writew(qts, b + CON, 0);
    }
    qtest_quit(qts);
}

static void test_irq_gic(void)
{
    irq_route("", "/machine/soc/gic", DST_GIC);
}

static void test_irq_main_r5(void)
{
    irq_route(",r5f=all", "/machine/soc/main-r5f0-0-vim", DST_MAIN_R5);
}

static void test_irq_mcu_r5(void)
{
    irq_route(",r5f=mcu0", "/machine/soc/mcu-r5f0-vim", DST_MCU_R5);
}

/*
 * TRM 12.1.3.3.9: with ST_EN 1, SSB 1 sets IRQSTATUS_RAW XRDY, RRDY, XUDF,
 * ROVR, ARDY and NACK; clearing SSB does not clear them; only writing 1
 * to them does (sheet 131: XRDY, RRDY, ARDY, NACK "Write '1' to clear"),
 * one bit at a time. Leaving test mode (ST_EN 0) clears nothing either.
 * Every instance.
 */
static void test_ssb_sticky(void)
{
    static const uint16_t bits[] = {
        ST_XRDY, ST_RRDY, ST_XUDF, ST_ROVR, ST_ARDY, ST_NACK,
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < NI2C; i++) {
        uint64_t b = i2c[i].base;
        uint16_t left = ST_SSB_BITS;

        qtest_writew(qts, b + CON, CON_EN);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                        ==, 0);
        qtest_writew(qts, b + SYSTEST, STST_EN | STST_SSB);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                        ==, ST_SSB_BITS);
        qtest_writew(qts, b + SYSTEST, STST_EN);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                        ==, ST_SSB_BITS);
        qtest_writew(qts, b + SYSTEST, 0);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                        ==, ST_SSB_BITS);
        /* writing 0 clears nothing */
        qtest_writew(qts, b + IRQSTATUS, 0);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                        ==, ST_SSB_BITS);
        for (int k = 0; k < ARRAY_SIZE(bits); k++) {
            qtest_writew(qts, b + IRQSTATUS, bits[k]);
            left &= ~bits[k];
            g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_SSB_BITS,
                            ==, left);
        }
        /* the other instances saw none of it */
        for (int j = i + 1; j < NI2C; j++) {
            g_assert_cmphex(qtest_readw(qts, i2c[j].base + IRQSTATUS_RAW) &
                            ST_SSB_BITS, ==, 0);
        }
        qtest_writew(qts, b + CON, 0);
    }
    qtest_quit(qts);
}

/*
 * The doc-* cases: WKUP_I2C0 (i2c[] entry 9) with the bus timing off, so
 * each step of a transfer has happened when the access that caused it
 * returns. EEPROM is the board ID EEPROM (two address bytes, then data);
 * NOBODY is an address nothing on the bus acknowledges.
 */
#define W               9
#define WB              (i2c[W].base)
#define EEPROM          0x50
#define NOBODY          0x51

static QTestState *doc_init(bool intercept)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-i2c.bus-timing=off");

    if (intercept) {
        qtest_irq_intercept_in(qts, "/machine/soc/gic");
    }
    qtest_writew(qts, WB + SYSC, SYSC_SRST);    /* I2C_CON 0: in reset */
    return qts;
}

static uint16_t rw(QTestState *qts, uint32_t off)
{
    return qtest_readw(qts, WB + off);
}

static void ww(QTestState *qts, uint32_t off, uint16_t v)
{
    qtest_writew(qts, WB + off, v);
}

static bool line(QTestState *qts)
{
    return qtest_get_irq(qts, GIC_IN(W));
}

static void doc_clear(QTestState *qts)
{
    ww(qts, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    ww(qts, IRQSTATUS, 0xffff);
}

/*
 * TRM 12.1.3.2.2.3: the module generates START and STOP when it is a
 * controller; sheet 131 I2C_CON STT and STP "[master mode only]". With
 * MST 0, STT (and STP) start nothing: no bus busy, no event. The same
 * access with MST 1 runs.
 */
static void test_doc_start_controller_only(void)
{
    QTestState *qts = doc_init(false);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_TRX | CON_STT | CON_STP);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, 0);
    g_assert_cmphex(rw(qts, SYSTEST) & STST_FUNC_LINES, ==, STST_FUNC_LINES);

    doc_clear(qts);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK | ST_BB), ==,
                    ST_ARDY);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.5 Table 12-20: NACK is set when no acknowledge is received
 * and ARDY when the access has been performed and the registers can be
 * accessed again; each signals the interrupt when its enable is set (the
 * level line of Table 12-14 at the GIC, appendix 002).
 */
static void test_doc_nack_ardy_irq(void)
{
    QTestState *qts = doc_init(true);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, IRQENABLE_SET, ST_NACK);
    ww(qts, SA, NOBODY);
    ww(qts, CNT, 1);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_NACK, ==, ST_NACK);
    g_assert_cmphex(rw(qts, IRQSTATUS) & ~ST_BB, ==, ST_NACK);
    g_assert_true(line(qts));
    ww(qts, IRQSTATUS, ST_NACK);
    g_assert_false(line(qts));

    ww(qts, IRQENABLE_CLR, 0xffff);
    doc_clear(qts);
    ww(qts, IRQENABLE_SET, ST_ARDY);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    /* acknowledged, the data still to come: no ARDY yet */
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==, 0);
    g_assert_false(line(qts));
    ww(qts, DATA, 0x00);
    g_assert_false(line(qts));
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_true(line(qts));
    ww(qts, IRQSTATUS, ST_ARDY);
    g_assert_false(line(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.4.1.1.3 Figures 12-19/12-20: I2C_CON written with 8603h /
 * 8601h (controller transmitter, STT with or without STP) or 8403h /
 * 8401h (controller receiver); I2C_EN takes the controller out of reset
 * and may be set in the same write as the mode bits. Set-up first as in
 * Figure 12-18 (prescaler and SCL times of Table 12-17 for 400 kbit/s,
 * target address, count) with the module still in reset.
 */
static void test_doc_con_one_write(void)
{
    QTestState *qts = doc_init(false);

    g_assert_cmphex(rw(qts, CON), ==, 0);
    ww(qts, PSC, 9);
    ww(qts, SCLL, 7);
    ww(qts, SCLH, 5);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 3);
    ww(qts, CON, 0x8603);                   /* EN, MST, TRX, STP, STT */
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_BB | ST_NACK), ==, ST_BB);
    ww(qts, DATA, 0x00);                    /* EEPROM offset 0x0020 ... */
    ww(qts, DATA, 0x20);
    ww(qts, DATA, 0xa5);                    /* ... := A5h */
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK | ST_BB), ==,
                    ST_ARDY);
    ww(qts, IRQSTATUS, 0xffff);

    /* read it back: 8601h (offset, no STOP), then 8403h (one byte) */
    ww(qts, CNT, 2);
    ww(qts, CON, 0x8601);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x20);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK | ST_BB), ==,
                    ST_ARDY | ST_BB);
    ww(qts, IRQSTATUS, 0xffff);
    ww(qts, CNT, 1);
    ww(qts, CON, 0x8403);                   /* EN, MST, STP, STT */
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, ST_RRDY);
    g_assert_cmphex(rw(qts, DATA), ==, 0xa5);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK | ST_AERR |
                                              ST_BB), ==, ST_ARDY);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.4.1.1.3 Figures 12-19/12-20, the expected command sequence
 * of a transfer in two phases: STT alone ((STT;STP) = (1;0)) ends the
 * access at DCOUNT with ARDY and the bus still busy; STP alone later
 * ((0;1)) sends the STOP: the bus is free (BB 0, BF), the hardware has
 * cleared STP and MST (the controller is a target again) and released
 * SCL (SYSTEST SCL/SDA *_FUNC line values high, sheet 131).
 */
static void test_doc_two_phase_stop(void)
{
    QTestState *qts = doc_init(false);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BB);
    g_assert_cmphex(rw(qts, CON), ==, CON_EN | CON_MST | CON_TRX);
    ww(qts, IRQSTATUS, ST_ARDY);

    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_BF);
    g_assert_cmphex(rw(qts, CON) & (CON_EN | CON_MST | CON_STT | CON_STP), ==,
                    CON_EN);
    g_assert_cmphex(rw(qts, SYSTEST) & STST_FUNC_LINES, ==, STST_FUNC_LINES);
    qtest_quit(qts);
}

/*
 * Note under TRM Figure 12-19: a transmitter whose receiver sent a NACK
 * can still hold data in the TX FIFO, and it can be cleared (sheet 131
 * I2C_BUF TXFIFO_CLR). Here the NACK is the address's (no QEMU target
 * NACKs a data byte): three bytes written before STT stay in the FIFO
 * (BUFSTAT FIFODEPTH gives its size; a write to the full FIFO sets AERR,
 * 12.1.3.4.1.1.1.6), TXFIFO_CLR empties it.
 */
static void test_doc_nack_txfifo_clr(void)
{
    QTestState *qts = doc_init(false);
    int depth;

    ww(qts, CON, CON_EN);
    depth = 8 << (rw(qts, BUFSTAT) >> 14);
    doc_clear(qts);
    ww(qts, DATA, 0x11);
    ww(qts, DATA, 0x22);
    ww(qts, DATA, 0x33);
    ww(qts, SA, NOBODY);
    ww(qts, CNT, 3);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_NACK | ST_BB), ==, ST_NACK);
    ww(qts, IRQSTATUS, 0xffff);
    for (int i = 3; i < depth; i++) {
        ww(qts, DATA, i);
    }
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_AERR, ==, 0);
    ww(qts, DATA, 0xee);                    /* the three are still there */
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);

    ww(qts, BUF, BUF_TXFIFO_CLR);
    ww(qts, IRQSTATUS, 0xffff);
    for (int i = 0; i < depth; i++) {
        ww(qts, DATA, i);
    }
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_AERR, ==, 0);
    ww(qts, BUF, BUF_TXFIFO_CLR);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.9 Table 12-21, TMODE 11 (loop-back): in controller
 * transmit mode a byte written to I2C_DATA comes back in I2C_DATA through
 * the FIFOs, and the interrupt request is generated as normal if enabled:
 * RRDY (RX threshold 1) on the line. SCL_O/SDA_O 1 keep the lines high.
 */
static void test_doc_loopback_irq(void)
{
    QTestState *qts = doc_init(true);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, BUF, 0);                        /* RXTRSH 0: one byte */
    ww(qts, IRQENABLE_SET, ST_RRDY);
    ww(qts, SYSTEST, STST_EN | STST_TMODE3 | STST_SCL_SDA_O);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, 0);
    g_assert_false(line(qts));
    ww(qts, DATA, 0x5a);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, ST_RRDY);
    g_assert_cmphex(rw(qts, IRQSTATUS) & ST_RRDY, ==, ST_RRDY);
    g_assert_true(line(qts));
    g_assert_cmphex(rw(qts, DATA), ==, 0x5a);
    ww(qts, IRQENABLE_CLR, 0xffff);
    g_assert_false(line(qts));
    ww(qts, SYSTEST, 0);
    ww(qts, CON, 0);
    qtest_quit(qts);
}

/* sheet 131 I2C_BUFSTAT RXSTAT: the bytes in the RX FIFO */
#define RXSTAT(v)       (((v) >> 8) & 0x3f)

/* Step the virtual clock in 0.5 us steps until one of @bits is raw */
static void wait_raw(QTestState *qts, uint16_t bits)
{
    for (int i = 0; i < 20000 && !(rw(qts, IRQSTATUS_RAW) & bits); i++) {
        qtest_clock_step(qts, 500);
    }
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & bits, !=, 0);
}

/*
 * TRM 12.1.3.3.7.1, the second way to serve the FIFO interrupts: on each
 * RRDY request the host reads RXTRSH + 1 bytes; the interrupt condition
 * is then gone, and the next request comes when the RX FIFO reaches its
 * threshold again. With the bus timing on (Table 12-17's 400 kbit/s
 * values for the 96 MHz SYS_CLK: a byte every 22.5 us) the bytes of an
 * 8-byte read from the board ID EEPROM come in one by one; threshold 4
 * (RXTRSH 3), RRDY_IE alone enabled. Each request comes with 4 bytes in
 * the FIFO (BUFSTAT RXSTAT), the 4 reads end it (raw and on the line),
 * and the second comes with the next 4 bytes.
 */
static void test_doc_rrdy_again(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-i2c.bus-timing=on");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    ww(qts, SYSC, SYSC_SRST);
    ww(qts, PSC, 9);
    ww(qts, SCLL, 7);
    ww(qts, SCLH, 5);
    ww(qts, CON, CON_EN);
    doc_clear(qts);
    /* the EEPROM's address pointer: offset 0 */
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    wait_raw(qts, ST_ARDY);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_NACK, ==, 0);
    ww(qts, IRQSTATUS, 0xffff);

    ww(qts, BUF, 3 << 8);                   /* RXTRSH 3: 4 bytes */
    ww(qts, IRQENABLE_SET, ST_RRDY);
    ww(qts, CNT, 8);
    ww(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_false(line(qts));
    for (int r = 0; r < 2; r++) {
        wait_raw(qts, ST_RRDY);
        g_assert_cmpuint(RXSTAT(rw(qts, BUFSTAT)), ==, 4);
        g_assert_true(line(qts));
        for (int k = 0; k < 4; k++) {
            (void)rw(qts, DATA);
        }
        ww(qts, IRQSTATUS, ST_RRDY);
        g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, 0);
        g_assert_false(line(qts));
    }
    wait_raw(qts, ST_ARDY);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_NACK | ST_AERR | ST_RRDY),
                    ==, 0);
    g_assert_cmpuint(RXSTAT(rw(qts, BUFSTAT)), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.7.1: having written the bytes it meant to for an XRDY
 * request, the host can stop the request by setting XRDY_IE in
 * I2C_IRQENABLE_CLR. The request leaves the line (and I2C_IRQSTATUS)
 * while the condition stays visible in I2C_IRQSTATUS_RAW (12.1.3.3.7.2:
 * the raw XRDY reflects the condition), and the transfer goes on by
 * polling. A 4-byte write (EEPROM offset, two data bytes), TX threshold
 * 2 (TXTRSH 1): after the first 2 bytes 2 are still due, XRDY holds.
 */
static void test_doc_xrdy_ie_clr(void)
{
    QTestState *qts = doc_init(true);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, BUF, 1);                        /* TXTRSH 1: 2 bytes */
    ww(qts, IRQENABLE_SET, ST_XRDY);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 4);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_XRDY, ==, ST_XRDY);
    g_assert_true(line(qts));
    ww(qts, DATA, 0x00);                    /* EEPROM offset 0x0030 */
    ww(qts, DATA, 0x30);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_XRDY, ==, ST_XRDY);
    g_assert_true(line(qts));

    ww(qts, IRQENABLE_CLR, ST_XRDY);
    g_assert_false(line(qts));
    g_assert_cmphex(rw(qts, IRQSTATUS) & ST_XRDY, ==, 0);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_XRDY, ==, ST_XRDY);

    ww(qts, DATA, 0x5a);
    ww(qts, DATA, 0xc3);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_XRDY | ST_NACK |
                                              ST_BB), ==, ST_ARDY);
    g_assert_false(line(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.5 Table 12-20: BF, bus free, is an event with its own
 * enable (BF_IE) that signals the interrupt; 12.1.3.2.2.3: the bus is busy
 * from the START and free after the STOP. A transfer in two phases (STT,
 * then STP; Figures 12-19/12-20) with BF_IE alone enabled: no BF while the
 * bus is held after the first phase, BF and the line at the STOP; written
 * 1 it is gone and the line low.
 */
static void test_doc_bf_irq(void)
{
    QTestState *qts = doc_init(true);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, IRQENABLE_SET, ST_BF);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_BB | ST_BF), ==, ST_BB);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BB);
    g_assert_false(line(qts));
    ww(qts, IRQSTATUS, ST_ARDY);

    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_BF);
    g_assert_cmphex(rw(qts, IRQSTATUS), ==, ST_BF);
    g_assert_true(line(qts));
    ww(qts, IRQSTATUS, ST_BF);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, 0);
    g_assert_false(line(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.5 Table 12-20: BB, the bus busy indicator, has no unmask
 * and no mask bit (sheet 131: I2C_IRQENABLE_SET bit 12 is reserved, read
 * 0): it is a status, never an interrupt source. With every enable set,
 * a bus held busy after an access without STP leaves the line low once
 * ARDY is cleared; the STOP brings the BF interrupt. Figures 12-21/12-22
 * (interrupt method) test for a free bus in I2C_IRQSTATUS[12] BB: it
 * reads the bus state there too (sheet 131 IRQSTATUS BB, R), 0 before
 * the START and after the STOP, 1 while the bus is held.
 */
static void test_doc_bb_no_enable(void)
{
    QTestState *qts = doc_init(true);

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, IRQENABLE_SET, 0xffff);
    g_assert_cmphex(rw(qts, IRQENABLE_SET) & ST_BB, ==, 0);
    g_assert_cmphex(rw(qts, IRQSTATUS) & ST_BB, ==, 0);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 2);
    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    ww(qts, DATA, 0x00);
    ww(qts, DATA, 0x00);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BB);
    g_assert_true(line(qts));
    ww(qts, IRQSTATUS, ST_ARDY);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_BB);
    g_assert_cmphex(rw(qts, IRQSTATUS), ==, ST_BB);
    g_assert_false(line(qts));

    ww(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW), ==, ST_BF);
    g_assert_cmphex(rw(qts, IRQSTATUS), ==, ST_BF);
    g_assert_true(line(qts));
    ww(qts, IRQENABLE_CLR, 0xffff);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.7.1, the first way to serve the FIFO interrupts: on each
 * request the host reads one byte and clears the interrupt; the module
 * raises it again as long as the condition holds. RX threshold 4
 * (RXTRSH 3), RRDY_IE alone enabled, an 8-byte read from the board ID
 * EEPROM (bus timing off: the 8 bytes are in the RX FIFO at once). After
 * each one-byte read and the write of 1 to RRDY the request is back while
 * 4 or more bytes remain (7, 6, 5, 4), and not once 3 remain (below the
 * threshold: the end of the transfer is the draining's, 12.1.3.3.7.3).
 */
static void test_doc_one_byte_per_request(void)
{
    QTestState *qts = doc_init(true);
    unsigned left = 8;

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, BUF, 3 << 8);                   /* RXTRSH 3: 4 bytes */
    ww(qts, IRQENABLE_SET, ST_RRDY);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 8);
    ww(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmpuint(RXSTAT(rw(qts, BUFSTAT)), ==, 8);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_RRDY | ST_NACK), ==,
                    ST_RRDY);
    g_assert_true(line(qts));
    while (left > 3) {
        (void)rw(qts, DATA);
        left--;
        ww(qts, IRQSTATUS, ST_RRDY);
        g_assert_cmpuint(RXSTAT(rw(qts, BUFSTAT)), ==, left);
        if (left >= 4) {
            g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, ST_RRDY);
            g_assert_true(line(qts));
        } else {
            g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_RRDY, ==, 0);
            g_assert_false(line(qts));
        }
    }
    for (; left; left--) {
        (void)rw(qts, DATA);
    }
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_AERR | ST_RRDY),
                    ==, ST_ARDY);
    ww(qts, IRQENABLE_CLR, 0xffff);
    qtest_quit(qts);
}

/*
 * TRM 12.1.3.3.7.3: a receive transfer that ends with fewer bytes in the
 * RX FIFO than its threshold raises RDR, and the host then reads as many
 * bytes as I2C_BUFSTAT RXSTAT gives; with them the transfer is complete
 * (the FIFO empty, ARDY; with STP the bus free, BF), and a further read
 * would be one more FIFO access than needed (AERR, 12.1.3.4.1.1.1.5 note).
 * RX threshold 8 (RXTRSH 7), a 5-byte read, RDR_IE alone enabled: RRDY
 * never comes, RDR does with RXSTAT 5.
 */
static void test_doc_rdr_read_rxstat(void)
{
    QTestState *qts = doc_init(true);
    unsigned n;

    ww(qts, CON, CON_EN);
    doc_clear(qts);
    ww(qts, BUF, 7 << 8);                   /* RXTRSH 7: 8 bytes */
    ww(qts, IRQENABLE_SET, ST_RDR);
    ww(qts, SA, EEPROM);
    ww(qts, CNT, 5);
    ww(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_RDR | ST_RRDY | ST_NACK), ==,
                    ST_RDR);
    g_assert_true(line(qts));
    n = RXSTAT(rw(qts, BUFSTAT));
    g_assert_cmpuint(n, ==, 5);
    for (unsigned k = 0; k < n; k++) {
        (void)rw(qts, DATA);
    }
    ww(qts, IRQSTATUS, ST_RDR);
    g_assert_cmpuint(RXSTAT(rw(qts, BUFSTAT)), ==, 0);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & (ST_RDR | ST_RRDY | ST_ARDY |
                                              ST_BF | ST_BB | ST_AERR), ==,
                    ST_ARDY | ST_BF);
    g_assert_false(line(qts));
    (void)rw(qts, DATA);
    g_assert_cmphex(rw(qts, IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);
    ww(qts, IRQENABLE_CLR, 0xffff);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-i2c-behav/irq-gic", test_irq_gic);
    qtest_add_func("/j784s4-i2c-behav/irq-main-r5", test_irq_main_r5);
    qtest_add_func("/j784s4-i2c-behav/irq-mcu-r5", test_irq_mcu_r5);
    qtest_add_func("/j784s4-i2c-behav/ssb-sticky", test_ssb_sticky);
    qtest_add_func("/j784s4-i2c-behav/doc-start-controller-only",
                   test_doc_start_controller_only);
    qtest_add_func("/j784s4-i2c-behav/doc-nack-ardy-irq",
                   test_doc_nack_ardy_irq);
    qtest_add_func("/j784s4-i2c-behav/doc-con-one-write",
                   test_doc_con_one_write);
    qtest_add_func("/j784s4-i2c-behav/doc-two-phase-stop",
                   test_doc_two_phase_stop);
    qtest_add_func("/j784s4-i2c-behav/doc-nack-txfifo-clr",
                   test_doc_nack_txfifo_clr);
    qtest_add_func("/j784s4-i2c-behav/doc-loopback-irq",
                   test_doc_loopback_irq);
    qtest_add_func("/j784s4-i2c-behav/doc-rrdy-again", test_doc_rrdy_again);
    qtest_add_func("/j784s4-i2c-behav/doc-xrdy-ie-clr",
                   test_doc_xrdy_ie_clr);
    qtest_add_func("/j784s4-i2c-behav/doc-bf-irq", test_doc_bf_irq);
    qtest_add_func("/j784s4-i2c-behav/doc-bb-no-enable",
                   test_doc_bb_no_enable);
    qtest_add_func("/j784s4-i2c-behav/doc-one-byte-per-request",
                   test_doc_one_byte_per_request);
    qtest_add_func("/j784s4-i2c-behav/doc-rdr-read-rxstat",
                   test_doc_rdr_read_rxstat);
    return g_test_run();
}
