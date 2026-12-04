/*
 * QTest for the J784S4 I2C controllers' transfer functions (ti-k3-i2c),
 * on the j784s4-evm's wkup_i2c0 with its board ID EEPROM (0x50) and
 * PMIC-A (TPS6594, 0x48): the 32-byte RX and TX FIFOs with their
 * thresholds and draining (RRDY/RDR, XRDY/XDR, BUFSTAT RXSTAT/TXSTAT,
 * ROVR, XUDF, AERR; TRM SPRUJ52E 12.1.3.3.7), NACK and bus holding, a
 * repeated START to another address, I2C_EN = 0, 10-bit addresses,
 * SYSTEST loop-back, and the access sequences of TI Linux 11.02.18's
 * i2c-omap (FIFO size from BUFSTAT) and TI U-Boot 11.02.18's
 * omap24xx_i2c (probe); and the bus timing of TRM 12.1.3.3.2.1 (the
 * timing-* cases, with the device's bus-timing on).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define B               0x42120000ULL   /* wkup_i2c0 */
#define SYSC            0x10
#define IRQSTATUS_RAW   0x24
#define IRQSTATUS       0x28
#define IRQENABLE_SET   0x2c
#define IRQENABLE_CLR   0x30
#define SYSS            0x90
#define BUF             0x94
#define CNT             0x98
#define DATA            0x9c
#define CON             0xa4
#define OA              0xa8
#define SA              0xac
#define SYSTEST         0xbc
#define BUFSTAT         0xc0

#define ST_AL    (1 << 0)
#define ST_NACK  (1 << 1)
#define ST_ARDY  (1 << 2)
#define ST_RRDY  (1 << 3)
#define ST_XRDY  (1 << 4)
#define ST_AERR  (1 << 7)
#define ST_BF    (1 << 8)
#define ST_XUDF  (1 << 10)
#define ST_ROVR  (1 << 11)
#define ST_BB    (1 << 12)
#define ST_RDR   (1 << 13)
#define ST_XDR   (1 << 14)
#define BUF_RXFIFO_CLR  (1 << 14)
#define BUF_TXFIFO_CLR  (1 << 6)
#define CON_EN   (1 << 15)
#define CON_MST  (1 << 10)
#define CON_TRX  (1 << 9)
#define CON_XSA  (1 << 8)
#define CON_STP  (1 << 1)
#define CON_STT  (1 << 0)

#define EEPROM   0x50
#define PMIC     0x48
#define DEV_REV  0x01           /* TPS6594 DEV_REV reads 0x82 */
#define SCRATCH_PAD_1   0xc9

static uint16_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readw(qts, B + off);
}

static void wr(QTestState *qts, uint32_t off, uint16_t v)
{
    qtest_writew(qts, B + off, v);
}

static QTestState *init(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                      "-global ti-k3-i2c.bus-timing=off");

    wr(qts, SYSC, 2);
    wr(qts, CON, CON_EN);
    return qts;
}

static void clear(QTestState *qts)
{
    wr(qts, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, IRQSTATUS, 0xffff);
}

/* A write message of @n bytes, written as the controller asks for them */
static bool tx(QTestState *qts, uint8_t addr, const uint8_t *b, int n,
               bool stop)
{
    clear(qts);
    wr(qts, SA, addr);
    wr(qts, CNT, n);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | (stop ? CON_STP : 0));
    for (int i = 0; i < n; i++) {
        wr(qts, DATA, b[i]);
    }
    return !(rd(qts, IRQSTATUS_RAW) & ST_NACK);
}

/* Reference read: the pointer, a repeated START, one DATA read a byte */
static void ref_read(QTestState *qts, uint8_t addr, const uint8_t *ptr,
                     int np, uint8_t *b, int n)
{
    g_assert_true(tx(qts, addr, ptr, np, false));
    wr(qts, CNT, n);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = rd(qts, DATA);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_AERR), ==,
                    ST_ARDY);
}

static void test_bufstat(void)
{
    QTestState *qts = init();

    /* FIFODEPTH 2: 32-byte FIFOs (sheet 131 BUFSTAT reset 0x8000) */
    g_assert_cmphex(rd(qts, BUFSTAT) >> 14, ==, 2);
    qtest_quit(qts);
}

/*
 * 40 bytes from the EEPROM with an RX threshold of 16: RRDY while 16 or
 * more are buffered, RDR for the tail, ROVR while the FIFO is full with
 * more to come, the STOP when the last byte is in, ARDY when it is read.
 */
static void test_rx_fifo(void)
{
    QTestState *qts = init();
    static const uint8_t off[2] = { 0, 0 };
    uint8_t ref[40], b[40];
    int n = 0;

    ref_read(qts, EEPROM, off, 2, ref, 40);
    g_assert_cmphex(ref[0], ==, 0xaa);          /* TI's magic */

    g_assert_true(tx(qts, EEPROM, off, 2, false));
    wr(qts, BUF, (15 << 8) | BUF_RXFIFO_CLR);
    wr(qts, IRQENABLE_SET, ST_RDR);             /* draining on (IC34) */
    wr(qts, IRQSTATUS, 0xffff);
    wr(qts, CNT, 40);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000 | (32 << 8));
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_RRDY | ST_ROVR | ST_BB);
    for (; n < 16; n++) {
        b[n] = rd(qts, DATA);
    }
    /* the 8 bytes left came in as the FIFO emptied: STOP, bus free */
    g_assert_cmphex(rd(qts, BUFSTAT) & 0x3f00, ==, 24 << 8);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_RRDY | ST_BF);
    for (; n < 32; n++) {
        b[n] = rd(qts, DATA);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_RDR | ST_BF);
    g_assert_cmphex(rd(qts, CON) & (CON_MST | CON_STP), ==, 0);
    for (; n < 40; n++) {
        b[n] = rd(qts, DATA);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);
    g_assert_cmpmem(b, 40, ref, 40);
    /* one read too many: AERR, 0 */
    g_assert_cmphex(rd(qts, DATA), ==, 0);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);
    qtest_quit(qts);
}

/*
 * 22 bytes to the EEPROM (2 offset, 20 data) with a TX threshold of 8:
 * XRDY while 8 or more are still to be written, XDR for the rest, XUDF
 * while the TX FIFO is empty, TXSTAT the bytes still to write.
 */
static void test_tx_fifo(void)
{
    QTestState *qts = init();
    uint8_t w[22] = { 0x01, 0x00 };
    static const uint8_t off[2] = { 0x01, 0x00 };
    uint8_t r[20];
    int n = 0;

    for (int i = 2; i < 22; i++) {
        w[i] = 0x30 + i;
    }
    clear(qts);
    wr(qts, BUF, 7 | BUF_TXFIFO_CLR);
    wr(qts, IRQENABLE_SET, ST_XDR);             /* draining on (IC34) */
    wr(qts, SA, EEPROM);
    wr(qts, CNT, 22);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XRDY | ST_XUDF | ST_BB);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000 | 22);
    for (; n < 8; n++) {
        wr(qts, DATA, w[n]);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XRDY | ST_XUDF | ST_BB);
    for (; n < 16; n++) {
        wr(qts, DATA, w[n]);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XDR | ST_XUDF | ST_BB);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000 | 6);
    for (; n < 22; n++) {
        wr(qts, DATA, w[n]);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000);
    ref_read(qts, EEPROM, off, 2, r, 20);
    g_assert_cmpmem(r, 20, w + 2, 20);

    /* bytes written before STT are sent first */
    clear(qts);
    wr(qts, DATA, 0x01);
    wr(qts, DATA, 0x05);
    wr(qts, DATA, 0x5a);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000);    /* no access: 0 */
    wr(qts, SA, EEPROM);
    wr(qts, CNT, 3);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);
    ref_read(qts, EEPROM, (const uint8_t[]){ 0x01, 0x05 }, 2, r, 1);
    g_assert_cmphex(r[0], ==, 0x5a);

    /* a write to a full TX FIFO: AERR, the byte dropped */
    clear(qts);
    for (int i = 0; i < 32; i++) {
        wr(qts, DATA, i);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_AERR, ==, 0);
    wr(qts, DATA, 0xee);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);
    clear(qts);
    qtest_quit(qts);
}

/*
 * An address NACK: NACK and ARDY, and the controller sends the STOP (BF,
 * bus free) with STP programmed or not (F2b, the HW-VERIFY at
 * k3_i2c_nack()); Linux's STP after the NACK then finds nothing to stop.
 */
static void test_nack(void)
{
    QTestState *qts = init();
    uint8_t z = 0;

    g_assert_false(tx(qts, EEPROM + 1, &z, 1, true));
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ~(ST_XRDY | ST_XUDF), ==,
                    ST_NACK | ST_ARDY | ST_BF);
    g_assert_cmphex(rd(qts, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);

    g_assert_false(tx(qts, EEPROM + 1, &z, 1, false));
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ~(ST_XRDY | ST_XUDF), ==,
                    ST_NACK | ST_ARDY | ST_BF);
    g_assert_cmphex(rd(qts, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);
    g_assert_cmphex(rd(qts, SYSTEST) & 0x1e0, ==, 0x1e0); /* SCL released */
    wr(qts, IRQSTATUS, 0xffff);
    /* as i2c-omap does; MST is 0 now, so the STP bit is only stored */
    wr(qts, CON, rd(qts, CON) | CON_STP);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, 0);
    /* the next transfer works */
    g_assert_true(tx(qts, EEPROM, &z, 1, true));
    qtest_quit(qts);
}

/*
 * A repeated START to another target: the PMIC's DEV_REV is read after a
 * pointer write to the EEPROM that ended without STOP (QEMU's I2C core
 * restarts the open target, so the controller ends it first).
 */
static void test_repeated_start_other(void)
{
    QTestState *qts = init();
    uint8_t p = DEV_REV, off[2] = { 0, 0 };

    g_assert_true(tx(qts, PMIC, &p, 1, true));          /* PMIC pointer */
    g_assert_true(tx(qts, EEPROM, off, 2, false));      /* no STOP */
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BB);
    wr(qts, IRQSTATUS, 0xffff);
    wr(qts, SA, PMIC);
    wr(qts, CNT, 1);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, DATA), ==, 0x82);
    qtest_quit(qts);
}

/* I2C_EN = 0 resets the functional part: FIFOs, transfer, status */
static void test_disable(void)
{
    QTestState *qts = init();
    uint8_t off[2] = { 0, 0 };

    g_assert_true(tx(qts, EEPROM, off, 2, false));
    wr(qts, CNT, 40);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, BUFSTAT) & 0x3f00, ==, 32 << 8);
    wr(qts, CON, 0);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, 0);
    g_assert_cmphex(rd(qts, SYSS), ==, 0);
    wr(qts, CON, CON_EN);
    g_assert_cmphex(rd(qts, SYSS), ==, 1);
    /* the bus is usable again */
    g_assert_true(tx(qts, EEPROM, off, 2, true));
    qtest_quit(qts);
}

/*
 * A 10-bit target address with no 10-bit target on the bus: the first
 * byte 11110100 (bus address 0x7A) is NACKed. The 10-bit transfers
 * themselves: j784s4-i2c-target-test /ten-bit-write, /ten-bit-read.
 */
static void test_ten_bit(void)
{
    QTestState *qts = init();

    clear(qts);
    wr(qts, SA, 0x250);
    wr(qts, CNT, 1);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_XSA | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_NACK | ST_ARDY | ST_BF);
    qtest_quit(qts);
}

/* SYSTEST loop-back (TMODE 3): transmitted bytes come back in DATA */
static void test_loopback(void)
{
    QTestState *qts = init();

    clear(qts);
    wr(qts, SYSTEST, 0xb005);
    wr(qts, SA, PMIC);
    wr(qts, CNT, 3);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_BB, ==, 0);   /* no bus */
    wr(qts, DATA, 0x11);
    wr(qts, DATA, 0x22);
    wr(qts, DATA, 0x33);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_ARDY, ==, ST_ARDY);
    g_assert_cmphex(rd(qts, BUFSTAT) & 0x3f00, ==, 3 << 8);
    g_assert_cmphex(rd(qts, DATA), ==, 0x11);
    g_assert_cmphex(rd(qts, DATA), ==, 0x22);
    g_assert_cmphex(rd(qts, DATA), ==, 0x33);
    wr(qts, SYSTEST, 0);
    qtest_quit(qts);
}

/*
 * TI Linux 11.02.18 i2c-omap with its FIFO: fifo_size = (8 << FIFODEPTH)
 * / 2 = 16 (omap_i2c_probe() l.1430-1440), threshold = len clamped to
 * 1..16 (omap_i2c_resize_fifo()), "threshold" bytes on each RRDY/XRDY and
 * buf_len on RDR/XDR (omap_i2c_xfer_data() l.1056-1160), ARDY ends the
 * message. Reads of 1..40 bytes must give exactly the bytes asked for.
 */
static bool lx_xfer_data(QTestState *qts, bool rx, uint8_t **buf, int *len,
                         int thr)
{
    for (int loops = 0; loops < 200; loops++) {
        uint16_t ie = rd(qts, IRQENABLE_SET);
        uint16_t stat = rd(qts, IRQSTATUS) & ie;
        int n;

        stat &= rx ? ~(ST_XDR | ST_XRDY) : ~(ST_RDR | ST_RRDY);
        if (!stat) {
            return false;
        }
        if (stat & ST_NACK) {
            wr(qts, IRQSTATUS, ST_NACK);
        }
        if (stat & ST_ARDY) {
            wr(qts, IRQSTATUS, ST_ARDY);
        }
        if (stat & (ST_ARDY | ST_NACK | ST_AL)) {
            wr(qts, IRQSTATUS, ST_RRDY | ST_RDR | ST_XRDY | ST_XDR | ST_ARDY);
            return true;
        }
        if (stat & (ST_RDR | ST_RRDY)) {
            n = (stat & ST_RDR) ? *len : thr;
            while (n--) {
                *(*buf)++ = rd(qts, DATA);
                (*len)--;
            }
            wr(qts, IRQSTATUS, (stat & ST_RDR) ? ST_RDR : ST_RRDY);
            continue;
        }
        if (stat & (ST_XDR | ST_XRDY)) {
            n = (stat & ST_XDR) ? *len : thr;
            while (n--) {
                wr(qts, DATA, *(*buf)++);
                (*len)--;
            }
            wr(qts, IRQSTATUS, (stat & ST_XDR) ? ST_XDR : ST_XRDY);
            continue;
        }
    }
    g_assert_not_reached();
}

static int lx_xfer_msg(QTestState *qts, uint8_t addr, uint8_t *buf, int len,
                       bool rx, bool stop)
{
    int fifo = (8 << (rd(qts, BUFSTAT) >> 14)) / 2;
    int thr = MIN(MAX(len, 1), fifo);
    int left = len;
    uint8_t *p = buf;
    uint16_t w = rd(qts, BUF);
    int tries = 0;

    if (rx) {
        w = (w & ~(0x3f << 8)) | ((thr - 1) << 8) | BUF_RXFIFO_CLR;
    } else {
        w = (w & ~0x3f) | (thr - 1) | BUF_TXFIFO_CLR;
    }
    wr(qts, BUF, w);
    wr(qts, SA, addr);
    wr(qts, CNT, len);
    wr(qts, BUF, rd(qts, BUF) | BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | (rx ? 0 : CON_TRX) |
       (stop ? CON_STP : 0));
    while (!lx_xfer_data(qts, rx, &p, &left, thr)) {
        g_assert_cmpint(++tries, <, 100);
    }
    return p - buf;
}

static void test_linux_fifo(void)
{
    QTestState *qts = init();
    uint8_t off[2] = { 0, 0 }, ref[64], b[64 + 8];

    g_assert_cmpint((8 << (rd(qts, BUFSTAT) >> 14)) / 2, ==, 16);
    ref_read(qts, EEPROM, off, 2, ref, 64);
    wr(qts, IRQENABLE_SET, ST_AL | ST_NACK | ST_ARDY | ST_RRDY | ST_XRDY |
       ST_RDR | ST_XDR);           /* i2c-omap's iestate with a FIFO */
    for (int len = 1; len <= 40; len++) {
        wr(qts, IRQSTATUS, 0xffff);
        g_assert_cmpint(lx_xfer_msg(qts, EEPROM, off, 2, false, false), ==, 2);
        memset(b, 0xa5, sizeof(b));
        g_assert_cmpint(lx_xfer_msg(qts, EEPROM, b, len, true, true), ==, len);
        g_assert_cmpmem(b, len, ref, len);
        for (int i = len; i < sizeof(b); i++) {
            g_assert_cmphex(b[i], ==, 0xa5);
        }
        g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_BB, ==, 0);
    }
    /* a 20-byte write (threshold 16, then XDR) and its read-back */
    {
        uint8_t w[22] = { 0x02, 0x00 }, r[20];

        for (int i = 2; i < 22; i++) {
            w[i] = 0x90 + i;
        }
        g_assert_cmpint(lx_xfer_msg(qts, EEPROM, w, 22, false, true), ==, 22);
        ref_read(qts, EEPROM, w, 2, r, 20);
        g_assert_cmpmem(r, 20, w + 2, 20);
    }
    qtest_quit(qts);
}

/*
 * TI U-Boot 11.02.18 omap24xx_i2c __omap24_i2c_probe() (l.482-536): STT,
 * STP and TRX with no data; a present target answers without NACK, and
 * U-Boot then "resets" with CON = MST | TRX and sends STP; an absent one
 * NACKs. wait_for_bb() then finds the bus free either way.
 */
static void test_uboot_probe(void)
{
    QTestState *qts = init();

    for (int i = 0; i < 2; i++) {
        uint8_t chip = i ? EEPROM + 1 : EEPROM;
        uint16_t st;

        wr(qts, IRQSTATUS, 0xffff);
        g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_BB, ==, 0);
        g_assert_cmphex(chip == rd(qts, OA), ==, 0);
        wr(qts, SA, chip);
        wr(qts, CNT, 0);
        wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_TRX | CON_STP);
        st = rd(qts, IRQSTATUS_RAW);
        g_assert_true(st & (ST_ARDY | ST_NACK));
        if (!i) {
            g_assert_cmphex(st & ST_NACK, ==, 0);
            wr(qts, CON, CON_MST | CON_TRX);
            wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STP);
        } else {
            g_assert_cmphex(st & ST_NACK, ==, ST_NACK);
        }
        wr(qts, IRQSTATUS, 0xffff);
        g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_BB, ==, 0);
    }
    qtest_quit(qts);
}

/*
 * A whole transfer with 32-bit accesses only, as TI's SBL and PDK drivers
 * make them (j784s4's F2, 2026-11-29). DATA is the 8-bit FIFO endpoint
 * (sheet 131 I2C_DATA 7:0, 15:8 and 31:16 reserved; TRM 12.1.3.1
 * "8-bit-wide data access"): a 32-bit write pushes bits 7:0 as one byte,
 * a 32-bit read pops one byte and reads 31:8 as 0.
 */
static uint32_t rdl(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, B + off);
}

static void wrl(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, B + off, v);
}

static void test_access32(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-i2c.bus-timing=off");
    static const uint8_t off[2] = { 0, 0 };
    uint8_t ref[8], p = SCRATCH_PAD_1;

    wrl(qts, SYSC, 0xffff0002);
    wrl(qts, CON, 0xffff0000 | CON_EN);
    g_assert_cmphex(rdl(qts, SYSS), ==, 1);

    /* write SCRATCH_PAD_1 = 0x3c: two DATA writes, one byte each */
    wrl(qts, BUF, 0xffff0000 | BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, SA, 0xffff0000 | PMIC);
    g_assert_cmphex(rdl(qts, SA), ==, PMIC);
    wrl(qts, CNT, 0xffff0002);
    g_assert_cmphex(rdl(qts, CNT), ==, 2);
    wrl(qts, CON, 0xffff0000 | CON_EN | CON_MST | CON_TRX | CON_STT |
        CON_STP);
    wrl(qts, DATA, 0xa5a5a500 | SCRATCH_PAD_1);
    g_assert_cmphex(rdl(qts, BUFSTAT) & 0x3f, ==, 1);  /* TXSTAT: 1 to go */
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_AERR), ==, 0);
    wrl(qts, DATA, 0x5a5a5a00 | 0x3c);
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) &
                    (ST_ARDY | ST_NACK | ST_AERR | ST_XUDF), ==, ST_ARDY);
    g_assert_cmphex(rdl(qts, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);

    /* read it back: the pointer, a repeated START, one 32-bit DATA read */
    wrl(qts, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, CNT, 1);
    wrl(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    wrl(qts, DATA, 0xffffff00 | p);
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, CNT, 1);
    wrl(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rdl(qts, BUFSTAT) & 0x3f00, ==, 1 << 8);
    g_assert_cmphex(rdl(qts, DATA), ==, 0x3c);
    g_assert_cmphex(rdl(qts, BUFSTAT) & 0x3f00, ==, 0);
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_AERR), ==,
                    ST_ARDY);

    /* 8 EEPROM bytes: each 32-bit DATA read pops exactly one */
    ref_read(qts, EEPROM, off, 2, ref, 8);
    wrl(qts, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, SA, EEPROM);
    wrl(qts, CNT, 2);
    wrl(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    wrl(qts, DATA, off[0]);
    wrl(qts, DATA, off[1]);
    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, CNT, 8);
    wrl(qts, BUF, 7 << 8);                      /* RXTRSH 7: RRDY at 8 */
    wrl(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & ST_RRDY, ==, ST_RRDY);
    g_assert_cmphex(rdl(qts, BUFSTAT) & 0x3f00, ==, 8 << 8);
    for (int i = 0; i < 8; i++) {
        g_assert_cmphex(rdl(qts, DATA), ==, ref[i]);
        g_assert_cmphex(rdl(qts, BUFSTAT) & 0x3f00, ==, (7 - i) << 8);
    }
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & (ST_ARDY | ST_AERR), ==,
                    ST_ARDY);
    /* one more read: empty FIFO, 0 and AERR */
    g_assert_cmphex(rdl(qts, DATA), ==, 0);
    g_assert_cmphex(rdl(qts, IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);
    qtest_quit(qts);
}

/*
 * TI's SBL Board_initBoardIdData() (PDK 11.02 board_info_ddr.c
 * l.259) reads the EVM's board ID EEPROM at 0x50, then the ENET1 board's
 * at 0x54, absent here. PDK i2c_api.c I2C_primeTransfer_v1 (polling, by
 * 32-bit accesses): wait for BB 0, CON = EN | MST | TRX, STT, poll
 * IRQSTATUS_RAW for XRDY/NACK/AL/AERR; on NACK it stops with NO_ACK and,
 * because a read follows, writes no STP; its next transfer waits for BB 0
 * again (seen spinning there with IRQSTATUS_RAW 0x1000, CON 0x8600,
 * CNT 2, SA 0x54 before the fix).
 */
static bool sbl_bus_free(QTestState *qts)
{
    for (int i = 0; i < 1000; i++) {
        if (!(rdl(qts, IRQSTATUS_RAW) & ST_BB)) {
            return true;
        }
    }
    return false;
}

static void test_sbl_nack(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-i2c.bus-timing=off");
    static const uint8_t off[2] = { 0, 0 };
    uint8_t ref[4];
    uint32_t st = 0;

    wrl(qts, SYSC, 2);
    wrl(qts, CON, CON_EN);
    ref_read(qts, EEPROM, off, 2, ref, 4);      /* the EVM's EEPROM */
    g_assert_true(sbl_bus_free(qts));

    wrl(qts, IRQSTATUS, 0xffffffff);
    wrl(qts, SA, 0x54);
    wrl(qts, CNT, 2);
    wrl(qts, CON, CON_EN | CON_MST | CON_TRX);
    wrl(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    for (int i = 0; i < 1000 && !st; i++) {
        st = rdl(qts, IRQSTATUS_RAW) & (ST_XRDY | ST_NACK | ST_AL | ST_AERR);
    }
    g_assert_cmphex(st & ST_NACK, ==, ST_NACK);
    wrl(qts, IRQSTATUS, ST_NACK);
    /* no STP: the bus is free all the same, and the next transfer runs */
    g_assert_true(sbl_bus_free(qts));
    g_assert_cmphex(rdl(qts, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);
    ref_read(qts, EEPROM, off, 2, ref, 4);
    g_assert_true(sbl_bus_free(qts));
    qtest_quit(qts);
}

/* SYSC SRST resets the controller, not the targets on its bus */
static void test_srst_keeps_targets(void)
{
    QTestState *qts = init();
    uint8_t w[2] = { SCRATCH_PAD_1, 0x5c }, p = SCRATCH_PAD_1, r;

    g_assert_true(tx(qts, PMIC, w, 2, true));
    wr(qts, SYSC, 2);
    wr(qts, CON, CON_EN);
    ref_read(qts, PMIC, &p, 1, &r, 1);
    g_assert_cmphex(r, ==, 0x5c);
    qtest_quit(qts);
}

/*
 * Bus timing (TRM SPRUJ52E 12.1.3.3.2.1, Tables 12-16 and 12-17), with
 * "bus-timing" on, the device's default (the tests above turn it off):
 * SCL period (SCLL + 7 + SCLH + 5) * (PSC + 1) / 96 MHz; the model counts
 * 10 periods for the START and the address byte, 9 a data byte, 1 the
 * STOP. BB is 1 from the START to the STOP (12.1.3.2.2.3).
 */
#define PSC             0xb0
#define SCLL            0xb4
#define SCLH            0xb8

static QTestState *init_timed(uint16_t psc, uint16_t scll, uint16_t sclh)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-i2c.bus-timing=on");

    wr(qts, SYSC, 2);
    wr(qts, PSC, psc);
    wr(qts, SCLL, scll);
    wr(qts, SCLH, sclh);
    wr(qts, CON, CON_EN);
    return qts;
}

/* Step the clock to @ns after the START, 1 ns before and at the event */
static void step_to(QTestState *qts, int64_t *now, int64_t ns)
{
    qtest_clock_step(qts, ns - *now);
    *now = ns;
}

static void timed_write(uint16_t psc, uint16_t scll, uint16_t sclh,
                        int64_t bit_ns)
{
    QTestState *qts = init_timed(psc, scll, sclh);
    int64_t now = 0;

    /* PMIC-A scratch pad: pointer and one byte, START and STOP */
    wr(qts, SA, PMIC);
    wr(qts, CNT, 2);
    wr(qts, DATA, SCRATCH_PAD_1);
    wr(qts, DATA, 0xa7);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW) & ST_BB, ==, 0);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    /* the address phase: BB at once, STT until it is over */
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    g_assert_cmphex(rd(qts, CON) & CON_STT, ==, CON_STT);
    g_assert_cmphex(rd(qts, SYSTEST) & 0x1e0, ==, 0);
    step_to(qts, &now, 10 * bit_ns - 1);
    g_assert_cmphex(rd(qts, CON) & CON_STT, ==, CON_STT);
    g_assert_cmphex(rd(qts, CNT), ==, 2);
    step_to(qts, &now, 10 * bit_ns);
    g_assert_cmphex(rd(qts, CON) & CON_STT, ==, 0);
    g_assert_cmphex(rd(qts, BUFSTAT) & 0x3f, ==, 0);
    /* the two data bytes */
    step_to(qts, &now, 19 * bit_ns - 1);
    g_assert_cmphex(rd(qts, CNT), ==, 2);
    step_to(qts, &now, 19 * bit_ns);
    g_assert_cmphex(rd(qts, CNT), ==, 1);
    step_to(qts, &now, 28 * bit_ns - 1);
    g_assert_cmphex(rd(qts, CNT), ==, 1);
    step_to(qts, &now, 28 * bit_ns);
    g_assert_cmphex(rd(qts, CNT), ==, 0);
    /* the STOP: still busy, no ARDY, until it is out */
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 29 * bit_ns - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 29 * bit_ns);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);
    g_assert_cmphex(rd(qts, CON), ==, CON_EN | CON_TRX);
    g_assert_cmphex(rd(qts, SYSTEST) & 0x1e0, ==, 0x1e0);
    qtest_quit(qts);
}

static void test_timing_write(void)
{
    /* Table 12-17: standard mode 100 kHz, fast mode 400 kHz */
    timed_write(23, 13, 15, 10000);
    timed_write(9, 7, 5, 2500);
    /* the registers at reset: 12 periods of SYS_CLK, 125 ns */
    timed_write(0, 0, 0, 125);
}

/*
 * A read with a repeated START at 100 kHz: the write without STP ends in
 * ARDY at its last byte with the bus held; the bytes of the read come 9
 * periods apart; the STOP follows the last byte; ARDY once DATA is read.
 */
static void test_timing_read(void)
{
    QTestState *qts = init_timed(23, 13, 15);
    const int64_t bit = 10000;
    int64_t now = 0;

    wr(qts, SA, PMIC);
    wr(qts, CNT, 1);
    wr(qts, DATA, DEV_REV);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    step_to(qts, &now, 19 * bit - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 19 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_ARDY);
    g_assert_cmphex(rd(qts, CON), ==, CON_EN | CON_MST | CON_TRX);
    step_to(qts, &now, 100 * bit);                  /* the bus stays held */
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_ARDY);
    wr(qts, IRQSTATUS, 0xffff);

    now = 0;
    wr(qts, BUF, 1 << 8);                           /* RX threshold 2 */
    wr(qts, IRQENABLE_SET, ST_RDR);                 /* draining on */
    wr(qts, CNT, 2);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    step_to(qts, &now, 19 * bit - 1);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000);
    step_to(qts, &now, 19 * bit);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8100);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 28 * bit - 1);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8100);
    step_to(qts, &now, 28 * bit);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8200);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_RRDY);
    step_to(qts, &now, 29 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_RRDY);
    g_assert_cmphex(rd(qts, DATA), ==, 0x82);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_RDR);
    (void)rd(qts, DATA);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_ARDY);
    qtest_quit(qts);
}

/* An absent target: NACK and ARDY after the address byte, STOP after it */
static void test_timing_nack(void)
{
    QTestState *qts = init_timed(23, 13, 15);
    const int64_t bit = 10000;
    int64_t now = 0;

    wr(qts, SA, 0x2f);
    wr(qts, CNT, 1);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    step_to(qts, &now, 10 * bit - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 10 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_NACK | ST_ARDY);
    step_to(qts, &now, 11 * bit - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_NACK | ST_ARDY);
    step_to(qts, &now, 11 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_NACK | ST_ARDY);

    /* without STP (TI's SBL, F2b): the same STOP one period later */
    wr(qts, IRQSTATUS, 0xffff);
    now = 0;
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    step_to(qts, &now, 10 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_NACK | ST_ARDY);
    step_to(qts, &now, 11 * bit - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_NACK | ST_ARDY);
    step_to(qts, &now, 11 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_NACK | ST_ARDY);
    g_assert_cmphex(rd(qts, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);

    /* with STB the start byte and its repeated START come first */
    wr(qts, IRQSTATUS, 0xffff);
    now = 0;
    wr(qts, CON, CON_EN | (1 << 11) | CON_MST | CON_TRX | CON_STT | CON_STP);
    step_to(qts, &now, 20 * bit - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 20 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_NACK | ST_ARDY);
    step_to(qts, &now, 21 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_NACK | ST_ARDY);

    /* I2C_EN = 0 in the middle of an address phase: nothing comes */
    wr(qts, IRQSTATUS, 0xffff);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    qtest_clock_step(qts, 5 * bit);
    wr(qts, CON, 0);
    qtest_clock_step(qts, 100 * bit);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, 0);
    qtest_quit(qts);
}

/*
 * HS mode (wkup_i2c0 has it, TRM 5.5.19.5), Table 12-17's values: PSC 1,
 * SCLL 115, SCLH 113 (F/S phase: 240 periods of 48 MHz, 5000 ns), HSSCLL
 * 12, HSSCLH 5 (29 periods of 96 MHz, 302 ns). The first START carries
 * the controller code at F/S speed (10 periods in the model), then the
 * address at HS speed; a repeated START stays in HS.
 */
static void test_timing_hs(void)
{
    QTestState *qts = init_timed(1, (12 << 8) | 115, (5 << 8) | 113);
    const int64_t fs = 5000, hs = 302;
    int64_t now = 0;

    wr(qts, SA, PMIC);
    wr(qts, CNT, 1);
    wr(qts, DATA, DEV_REV);
    wr(qts, CON, CON_EN | (1 << 12) | CON_MST | CON_TRX | CON_STT);
    step_to(qts, &now, 10 * fs + 10 * hs - 1);
    g_assert_cmphex(rd(qts, CON) & CON_STT, ==, CON_STT);
    step_to(qts, &now, 10 * fs + 10 * hs);
    g_assert_cmphex(rd(qts, CON) & CON_STT, ==, 0);
    step_to(qts, &now, 10 * fs + 19 * hs - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB);
    step_to(qts, &now, 10 * fs + 19 * hs);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_ARDY);
    wr(qts, IRQSTATUS, 0xffff);

    now = 0;
    wr(qts, CNT, 1);
    wr(qts, CON, CON_EN | (1 << 12) | CON_MST | CON_STT | CON_STP);
    step_to(qts, &now, 19 * hs - 1);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000);
    step_to(qts, &now, 19 * hs);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8100);
    step_to(qts, &now, 20 * hs - 1);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BB | ST_RRDY);
    step_to(qts, &now, 20 * hs);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF | ST_RRDY);
    g_assert_cmphex(rd(qts, DATA), ==, 0x82);
    qtest_quit(qts);
}

/*
 * SYSTEST TMODE 2, the SCL clock test (TRM Table 12-21): SCL runs with
 * tLOW (SCLL + 7) and tHIGH (SCLH + 5) periods of INTERNAL_CLK (Table
 * 12-16); at 100 kHz 5 us each. The qtest clock starts at 0.
 */
static void test_timing_scl_clock(void)
{
    QTestState *qts = init_timed(23, 13, 15);

    wr(qts, SYSTEST, 0xa000);                       /* ST_EN, TMODE 2 */
    for (int k = 0; k < 6; k++) {
        bool high = k & 1;

        g_assert_cmphex(rd(qts, SYSTEST), ==,
                        0xa060 | (high ? 0x188 : 0));
        qtest_clock_step(qts, 4999);
        g_assert_cmphex(rd(qts, SYSTEST), ==,
                        0xa060 | (high ? 0x188 : 0));
        qtest_clock_step(qts, 1);
    }
    wr(qts, SYSTEST, 0);
    g_assert_cmphex(rd(qts, SYSTEST), ==, 0x1e0);
    qtest_quit(qts);
}

/*
 * Migration in the middle of a transfer (vmstate ti-k3-i2c version 2: the
 * bus step under way and its timer): a 2-byte write to the PMIC's scratch
 * pad is migrated while its first data byte is on the bus; the
 * destination finishes it at the same bus times, and the byte is in the
 * target. The qtest accelerator's virtual clock is not migrated, so the
 * destination's is set to the source's (as j784s4-vmstate-test does).
 */
static void wait_migration(QTestState *qts)
{
    for (int i = 0; i < 30000; i++) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        g_autofree char *st = g_strdup(qdict_haskey(ret, "status") ?
                                       qdict_get_str(ret, "status") : "none");

        qobject_unref(rsp);
        g_assert_cmpstr(st, !=, "failed");
        if (!strcmp(st, "completed")) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

static void test_timing_migrate(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-i2c-XXXXXX", NULL);
    g_autofree char *uri = g_strdup_printf("unix:%s/mig.sock", dir);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    QTestState *src = init_timed(23, 13, 15), *dst;
    const int64_t bit = 10000;
    int64_t t0, t, now;

    g_assert(dir);
    dst = qtest_init("-machine j784s4-evm -global ti-k3-i2c.bus-timing=on "
                     "-incoming defer");
    wr(src, SA, PMIC);
    wr(src, CNT, 2);
    wr(src, DATA, SCRATCH_PAD_1);
    wr(src, DATA, 0x3d);
    t0 = qtest_clock_step(src, 1);
    wr(src, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    t = qtest_clock_step(src, 15 * bit);            /* in the first byte */
    g_assert_cmpint(t, ==, t0 + 15 * bit);
    g_assert_cmphex(rd(src, IRQSTATUS_RAW), ==, ST_BB);
    g_assert_cmphex(rd(src, CNT), ==, 2);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmpint(qtest_clock_set(dst, t), ==, t);
    now = 15 * bit;
    g_assert_cmphex(rd(dst, IRQSTATUS_RAW), ==, ST_BB);
    g_assert_cmphex(rd(dst, CNT), ==, 2);
    g_assert_cmphex(rd(dst, PSC), ==, 23);
    step_to(dst, &now, 19 * bit - 1);
    g_assert_cmphex(rd(dst, CNT), ==, 2);
    step_to(dst, &now, 19 * bit);
    g_assert_cmphex(rd(dst, CNT), ==, 1);
    step_to(dst, &now, 29 * bit - 1);
    g_assert_cmphex(rd(dst, IRQSTATUS_RAW), ==, ST_BB);
    step_to(dst, &now, 29 * bit);
    g_assert_cmphex(rd(dst, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);

    /* the byte is in the PMIC: pointer, repeated START, one byte back */
    wr(dst, IRQSTATUS, 0xffff);
    wr(dst, CNT, 1);
    wr(dst, DATA, SCRATCH_PAD_1);
    wr(dst, CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    qtest_clock_step(dst, 19 * bit);
    g_assert_cmphex(rd(dst, IRQSTATUS_RAW), ==, ST_BB | ST_ARDY);
    wr(dst, CNT, 1);
    wr(dst, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    qtest_clock_step(dst, 20 * bit);
    g_assert_cmphex(rd(dst, DATA), ==, 0x3d);
    qtest_quit(dst);
    unlink(sock);
    rmdir(dir);
}

/*
 * Draining is off until RDR_IE / XDR_IE enable it (TRM 12.1.3.3.7.3:
 * draining starts out disabled; 12.1.3.3.7.2: with draining on, software
 * may poll RDR and XDR as well; the HW-VERIFY at k3_i2c_update_cond()).
 * With the enable 0, a transfer
 * shorter than the threshold shows neither RDR/RRDY nor XDR/XRDY in
 * IRQSTATUS_RAW, BUFSTAT still tells the bytes; setting the enable
 * raises the bit (in IRQSTATUS too), clearing it drops it again.
 */
static void test_drain_disabled(void)
{
    QTestState *qts = init();
    static const uint8_t off[2] = { 0x01, 0x80 };
    const uint8_t w[3] = { 0x01, 0x80, 0xc5 };
    uint8_t ref[5], b[5], r;

    ref_read(qts, EEPROM, (const uint8_t[]){ 0, 0 }, 2, ref, 5);

    /* RX: RXTRSH 7 (threshold 8), a 5-byte read, IRQENABLE 0 */
    g_assert_cmphex(rd(qts, IRQENABLE_SET), ==, 0);
    g_assert_true(tx(qts, EEPROM, (const uint8_t[]){ 0, 0 }, 2, false));
    wr(qts, BUF, (7 << 8) | BUF_RXFIFO_CLR);
    wr(qts, IRQSTATUS, 0xffff);
    wr(qts, CNT, 5);
    wr(qts, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000 | (5 << 8));
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF);
    wr(qts, IRQENABLE_SET, ST_RDR);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_RDR | ST_BF);
    g_assert_cmphex(rd(qts, IRQSTATUS), ==, ST_RDR);
    wr(qts, IRQENABLE_CLR, ST_RDR);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_BF);
    for (int i = 0; i < 5; i++) {
        b[i] = rd(qts, DATA);
    }
    g_assert_cmpmem(b, 5, ref, 5);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);

    /* TX: TXTRSH 7 (threshold 8), a 3-byte write, IRQENABLE 0 */
    wr(qts, BUF, 7 | BUF_TXFIFO_CLR);
    wr(qts, IRQSTATUS, 0xffff);
    wr(qts, SA, EEPROM);
    wr(qts, CNT, 3);
    wr(qts, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, BUFSTAT), ==, 0x8000 | 3);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XUDF | ST_BB);
    wr(qts, IRQENABLE_SET, ST_XDR);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XDR | ST_XUDF | ST_BB);
    g_assert_cmphex(rd(qts, IRQSTATUS), ==, ST_XDR | ST_BB);
    wr(qts, IRQENABLE_CLR, ST_XDR);
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_XUDF | ST_BB);
    /* the host knows the length (DCOUNT modulo the threshold) */
    for (int i = 0; i < 3; i++) {
        wr(qts, DATA, w[i]);
    }
    g_assert_cmphex(rd(qts, IRQSTATUS_RAW), ==, ST_ARDY | ST_BF);
    ref_read(qts, EEPROM, off, 2, &r, 1);
    g_assert_cmphex(r, ==, 0xc5);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-i2c/xfer/bufstat", test_bufstat);
    qtest_add_func("/j784s4-i2c/xfer/rx-fifo", test_rx_fifo);
    qtest_add_func("/j784s4-i2c/xfer/tx-fifo", test_tx_fifo);
    qtest_add_func("/j784s4-i2c/xfer/drain-disabled", test_drain_disabled);
    qtest_add_func("/j784s4-i2c/xfer/nack", test_nack);
    qtest_add_func("/j784s4-i2c/xfer/repeated-start-other",
                   test_repeated_start_other);
    qtest_add_func("/j784s4-i2c/xfer/disable", test_disable);
    qtest_add_func("/j784s4-i2c/xfer/ten-bit", test_ten_bit);
    qtest_add_func("/j784s4-i2c/xfer/loopback", test_loopback);
    qtest_add_func("/j784s4-i2c/xfer/linux-fifo", test_linux_fifo);
    qtest_add_func("/j784s4-i2c/xfer/uboot-probe", test_uboot_probe);
    qtest_add_func("/j784s4-i2c/xfer/access32", test_access32);
    qtest_add_func("/j784s4-i2c/xfer/sbl-nack", test_sbl_nack);
    qtest_add_func("/j784s4-i2c/xfer/srst-keeps-targets",
                   test_srst_keeps_targets);
    qtest_add_func("/j784s4-i2c/xfer/timing-write", test_timing_write);
    qtest_add_func("/j784s4-i2c/xfer/timing-read", test_timing_read);
    qtest_add_func("/j784s4-i2c/xfer/timing-nack", test_timing_nack);
    qtest_add_func("/j784s4-i2c/xfer/timing-hs", test_timing_hs);
    qtest_add_func("/j784s4-i2c/xfer/timing-scl-clock",
                   test_timing_scl_clock);
    qtest_add_func("/j784s4-i2c/xfer/timing-migrate", test_timing_migrate);
    return g_test_run();
}
