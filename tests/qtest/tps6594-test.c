/*
 * QTest for the TPS6594-Q1 PMIC (PMIC-A) at wkup_i2c0 0x48 on the
 * j784s4-evm machine, reached through the OMAP I2C (V2) registers: DEV_REV,
 * a register write and read back with auto-increment, write-1-to-clear
 * interrupt status, the pages that answer; register reads in the order
 * and with the status handling of Linux's i2c-omap, and the receive FIFO
 * clear.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_I2C0_BASE       0x42120000ULL
#define MCU_I2C0_BASE        0x40b00000ULL     /* PMIC-A's I2C2 */
#define I2C_V2_SYSC          0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_IRQSTATUS     0x28
#define I2C_V2_IRQENABLE_SET 0x2c
#define I2C_V2_BUF           0x94
#define I2C_V2_SYSS          0x90
#define I2C_V2_BUFSTAT       0xc0
#define I2C_V2_CNT           0x98
#define I2C_V2_DATA          0x9c
#define I2C_V2_CON           0xa4
#define I2C_V2_SA            0xac

#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_AL     (1 << 0)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_STAT_ARDY   (1 << 2)
#define I2C_STAT_RRDY   (1 << 3)
#define I2C_STAT_XRDY   (1 << 4)
#define I2C_STAT_RDR    (1 << 13)
#define I2C_STAT_XDR    (1 << 14)
#define I2C_BUF_RXFIF_CLR (1 << 14)
#define I2C_BUF_TXFIF_CLR (1 << 6)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

#define PMIC_ADDR       0x48
/*
 * Page 4 (watchdog) at I2C2_ID 0x12 on MCU_I2C0: GPIO1/2 are SCL_I2C2/
 * SDA_I2C2 in the EVM's NVM, and then "I2C1 interface no longer has access
 * to the Watchdog registers" (SLVSEA7B 8.5, 8.6.1; SLVUCI2A Table 4-11).
 */
#define PMIC_WD_ADDR    0x12
#define PMIC_PATH       "/machine/pmic-a"

#define DEV_REV         0x01
#define BUCK1_VOUT_1    0x0e
#define LDO1_VOUT       0x23
#define INT_TOP         0x5a
#define INT_FSM_ERR     0x69
#define INT_ESM         0x6c
#define RTC_SECONDS     0xb5
#define RTC_HOURS       0xb7
#define ALARM_SECONDS   0xbc
#define RTC_CTRL_1      0xc2
#define RTC_INTERRUPTS  0xc5
#define RTC_STATUS      0xc4
#define SCRATCH_PAD_1   0xc9
#define WD_QA_CFG       0x07    /* page 4 */
#define WD_ERR_STATUS   0x08    /* page 4 */

static void pmic_write1(QTestState *qts, uint8_t reg, uint8_t v);

/*
 * After the power-up BIST_PASS_INT and ENABLE_INT are pending and the
 * ENABLE_INT, an ON request, holds ACTIVE until software has set the
 * NSLEEP bits and cleared it (SLVUCI2A 6.1, 6.2; TI's Linux tps6594-core
 * does so at probe): done here, so that the cases start from a quiet,
 * acknowledged ACTIVE.
 */
static QTestState *pmic_init_args(const char *args)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm %s", args);

    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
    pmic_write1(qts, 0x86, 0x03);               /* NSLEEP1B, NSLEEP2B */
    pmic_write1(qts, 0x66, 0x01);               /* BIST_PASS_INT */
    pmic_write1(qts, 0x65, 0x26);               /* ENABLE_INT, RTC, SOFT */
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
    qtest_writew(qts, MCU_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, MCU_I2C0_BASE + I2C_V2_SYSS);
    return qts;
}

/* the power sequences take up to 16.5 ms (SLVUCI2A Figures 5-3 .. 5-13) */
#define SEQ_NS          (20 * 1000 * 1000)

static QTestState *pmic_init(void)
{
    return pmic_init_args("");
}

/* The controller PMIC-A's address @addr is on. */
static uint64_t pmic_bus(uint8_t addr)
{
    return addr == PMIC_WD_ADDR ? MCU_I2C0_BASE : WKUP_I2C0_BASE;
}

/* Returns true if the target acknowledged. */
static bool pmic_tx(QTestState *qts, uint8_t addr, const uint8_t *b, int n,
                    bool stop)
{
    qtest_writew(qts, pmic_bus(addr) + I2C_V2_SA, addr);
    qtest_writew(qts, pmic_bus(addr) + I2C_V2_CNT, n);
    qtest_writew(qts, pmic_bus(addr) + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, pmic_bus(addr) + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, pmic_bus(addr) + I2C_V2_IRQSTATUS_RAW) &
             I2C_STAT_NACK);
}

/* Register byte, repeated start, n bytes read (as dm_i2c_read, regmap). */
static void pmic_read(QTestState *qts, uint8_t addr, uint8_t reg,
                      uint8_t *b, int n)
{
    g_assert_true(pmic_tx(qts, addr, &reg, 1, false));
    qtest_writew(qts, pmic_bus(addr) + I2C_V2_CNT, n);
    qtest_writew(qts, pmic_bus(addr) + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, pmic_bus(addr) + I2C_V2_DATA) & 0xff;
    }
}

static uint8_t pmic_read1(QTestState *qts, uint8_t addr, uint8_t reg)
{
    uint8_t v;

    pmic_read(qts, addr, reg, &v, 1);
    return v;
}

static void pmic_write1_at(QTestState *qts, uint8_t addr, uint8_t reg,
                           uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(pmic_tx(qts, addr, b, 2, true));
}

static void pmic_write1(QTestState *qts, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(pmic_tx(qts, PMIC_ADDR, b, 2, true));
}

/* DEV_REV and reset values; page 4 (watchdog) answers at 0x12 on I2C2. */
static void test_id(void)
{
    QTestState *qts = pmic_init();

    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, DEV_REV), ==, 0x82);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS), ==, 0x80);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, WD_QA_CFG), ==, 0x0a);
    /* NVM-defined VOUTs: the EVM's rails, 1.1 V and 1.8 V. */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, BUCK1_VOUT_1), ==, 0x73);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, LDO1_VOUT), ==, 0x38);
    qtest_quit(qts);
}

/*
 * The PMIC-A NVM (TI SLVUCI2A tables 4-2 to 4-11, TPS6594133A-Q1): ID,
 * regulator control after TO_ACTIVE, GPIO and NPWRON configuration.
 */
static void test_nvm_defaults(void)
{
    QTestState *qts = pmic_init();
    static const struct {
        uint8_t reg, val;
    } want[] = {
        { 0x01, 0x82 }, { 0x02, 0x3a }, { 0x03, 0x05 },  /* DEV_REV, NVM */
        { 0x04, 0x21 }, { 0x05, 0x2c },     /* BUCK1 on, 5.5 A 2.5 mV/us */
        { 0x06, 0x20 },                     /* BUCK2 (buck12 phase) off */
        { 0x0b, 0x2b }, { 0x0d, 0x1c },     /* BUCK4_CONF, BUCK5_CONF */
        { 0x14, 0xb2 }, { 0x18, 0x1b },     /* BUCK4_VOUT_1, PG window */
        { 0x1d, 0x31 }, { 0x20, 0x31 },     /* LDO1, LDO4 on with VMON */
        { 0x24, 0x74 }, { 0x28, 0x3f },     /* LDO2 3.3 V, 10 % window */
        { 0x2b, 0x01 }, { 0x2c, 0x7f },     /* VCCA */
        { 0x31, 0x20 }, { 0x33, 0x50 },     /* GPIO1 SCL_I2C2, 3 NERR_SOC */
        /* GPIO9: DISABLE_WDOG (48h) in the NVM, the output EN_3V3_VIO
         * after INIT (SLVUCI2A Table 7-1) */
        { 0x37, 0x30 }, { 0x39, 0x01 },     /* GPIO7 NERR_MCU, 9 EN_3V3 */
        { 0x3b, 0x43 }, { 0x3c, 0x01 },     /* GPIO11 NRSTOUT_SOC, NPWRON */
        { 0x7d, 0x00 }, { 0x8a, 0x1f },     /* CONFIG_1, FREQ_SEL */
        { 0xc3, 0xe0 }, { 0xcd, 0x2d },     /* RTC_CTRL_2, PFSM_DELAY_1 */
        { 0x41, 0xa5 }, { 0x44, 0x1a },     /* RAIL_SEL_1, FSM_TRIG_SEL_1 */
        { 0x51, 0x3d }, { 0x81, 0x1b },     /* MASK_GPIO9_11, MISC_CTRL */
    };

    for (int i = 0; i < ARRAY_SIZE(want); i++) {
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, want[i].reg), ==,
                        want[i].val);
    }
    qtest_quit(qts);
}

/* A write and read back, with auto-increment both ways. */
static void test_write_read(void)
{
    QTestState *qts = pmic_init();
    uint8_t w[5] = { SCRATCH_PAD_1, 0x11, 0x22, 0xba, 0x44 };
    uint8_t r[4];

    g_assert_true(pmic_tx(qts, PMIC_ADDR, w, 5, true));
    pmic_read(qts, PMIC_ADDR, SCRATCH_PAD_1, r, 4);
    g_assert_cmpmem(r, 4, w + 1, 4);
    /* Page 1 is its own register file at 0x49. */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR + 1, SCRATCH_PAD_1), ==, 0);
    /* RTC_STATUS RUN follows RTC_CTRL_1 STOP_RTC. */
    pmic_write1(qts, RTC_CTRL_1, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS), ==, 0x82);
    qtest_quit(qts);
}

/*
 * One run of Linux's i2c-omap interrupt thread, omap_i2c_xfer_data() (TI
 * Linux 6.12.57 drivers/i2c/busses/i2c-omap.c), for a FIFO threshold of 1:
 * NACK and AL first, then ARDY ends the message (acking RRDY and XRDY
 * with it, without reading DATA), then RRDY reads one byte, XRDY writes
 * one. Returns true when the message is complete, false for -EAGAIN.
 */
static bool drv_xfer_data(QTestState *qts, bool receiver, uint8_t **buf)
{
    uint64_t b = WKUP_I2C0_BASE;
    uint16_t ie = I2C_STAT_AL | I2C_STAT_NACK | I2C_STAT_ARDY |
                  I2C_STAT_RRDY | I2C_STAT_XRDY;

    for (;;) {
        uint16_t stat = qtest_readw(qts, b + I2C_V2_IRQSTATUS) & ie;

        stat &= receiver ? ~I2C_STAT_XRDY : ~I2C_STAT_RRDY;
        if (!stat) {
            return false;
        }
        if (stat & I2C_STAT_NACK) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_NACK);
            if (!(stat & ~I2C_STAT_NACK)) {
                return false;
            }
        }
        if (stat & I2C_STAT_AL) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_AL);
        }
        if (stat & I2C_STAT_ARDY) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_ARDY);
        }
        if (stat & (I2C_STAT_ARDY | I2C_STAT_NACK | I2C_STAT_AL)) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS,
                         I2C_STAT_RRDY | I2C_STAT_XRDY | I2C_STAT_ARDY);
            return true;
        }
        if (stat & I2C_STAT_RRDY) {
            *(*buf)++ = qtest_readw(qts, b + I2C_V2_DATA);
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_RRDY);
            continue;
        }
        if (stat & I2C_STAT_XRDY) {
            qtest_writew(qts, b + I2C_V2_DATA, *(*buf)++);
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_XRDY);
            continue;
        }
    }
}

/* One message as omap_i2c_xfer_msg() programs it (FIFO threshold 1). */
static void drv_xfer_msg(QTestState *qts, uint8_t addr, uint8_t *buf,
                         bool rd, bool stop)
{
    uint64_t b = WKUP_I2C0_BASE;

    qtest_writew(qts, b + I2C_V2_BUF,
                 rd ? I2C_BUF_RXFIF_CLR : I2C_BUF_TXFIF_CLR);
    qtest_writew(qts, b + I2C_V2_SA, addr);
    qtest_writew(qts, b + I2C_V2_CNT, 1);
    qtest_writew(qts, b + I2C_V2_BUF, qtest_readw(qts, b + I2C_V2_BUF) |
                 I2C_BUF_RXFIF_CLR | I2C_BUF_TXFIF_CLR);
    qtest_writew(qts, b + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT |
                 (rd ? 0 : I2C_CON_TRX) | (stop ? I2C_CON_STP : 0));
    while (!drv_xfer_data(qts, rd, &buf)) {
        /* the next interrupt */
    }
}

/*
 * regmap's read of one register over i2c-omap: the register pointer
 * (one byte, no STOP), then a repeated start and one byte read, into
 * the same buffer every time (regmap's work_buf). After the pointer
 * write the controller must report ARDY once: if ARDY comes back after
 * the driver acked it, the read message's first interrupt sees ARDY with
 * RRDY and ends the message without reading DATA, and Linux keeps the
 * previous register's byte.
 */
static void test_linux_regmap_reads(void)
{
    QTestState *qts = pmic_init();
    uint8_t regs[] = { DEV_REV, LDO1_VOUT, RTC_STATUS, BUCK1_VOUT_1,
                       DEV_REV };
    uint8_t want[] = { 0x82, 0x38, 0x80, 0x73, 0x82 };
    uint8_t val = 0xff;

    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_IRQENABLE_SET,
                 I2C_STAT_AL | I2C_STAT_NACK | I2C_STAT_ARDY |
                 I2C_STAT_RRDY | I2C_STAT_XRDY);
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        uint8_t reg = regs[i];

        drv_xfer_msg(qts, PMIC_ADDR, &reg, false, false);
        g_assert_cmphex(qtest_readw(qts, WKUP_I2C0_BASE +
                                    I2C_V2_IRQSTATUS_RAW) &
                        I2C_STAT_ARDY, ==, 0);
        drv_xfer_msg(qts, PMIC_ADDR, &val, true, true);
        g_assert_cmphex(val, ==, want[i]);
    }
    qtest_quit(qts);
}

/*
 * i2c-omap as TI Linux 6.12.57 runs a message with the FIFO (its
 * fifo_size is half the FIFODEPTH that I2C_BUFSTAT reports: 8 / 2 = 4):
 * omap_i2c_resize_fifo() sets the RX or TX threshold to the message
 * length clamped to 1..4, and omap_i2c_xfer_data() moves "threshold"
 * bytes on each RRDY or XRDY and the rest of the message (buf_len) on
 * RDR or XDR, without checking buf_len on RRDY/XRDY. A controller that
 * raises RRDY for fewer bytes than the threshold makes the driver read
 * past the end of the message buffer: rtc-tps6594's 6-byte alarm read
 * into a stack array got 8 bytes ("stack-protector: Kernel stack is
 * corrupted in: tps6594_rtc_read_alarm"). Returns the bytes the driver
 * moved.
 */
#define DRV_FIFO_SIZE 4

static bool drv_fifo_xfer_data(QTestState *qts, bool receiver, uint8_t **buf,
                               int *buf_len, int thr)
{
    uint64_t b = WKUP_I2C0_BASE;

    for (int loops = 0; loops < 100; loops++) {
        uint16_t ie = qtest_readw(qts, b + I2C_V2_IRQENABLE_SET);
        uint16_t stat = qtest_readw(qts, b + I2C_V2_IRQSTATUS) & ie;
        int n;

        stat &= receiver ? ~(I2C_STAT_XDR | I2C_STAT_XRDY)
                         : ~(I2C_STAT_RDR | I2C_STAT_RRDY);
        if (!stat) {
            return false;
        }
        if (stat & I2C_STAT_NACK) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_NACK);
        }
        if (stat & I2C_STAT_AL) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_AL);
        }
        if (stat & I2C_STAT_ARDY) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS, I2C_STAT_ARDY);
        }
        if (stat & (I2C_STAT_ARDY | I2C_STAT_NACK | I2C_STAT_AL)) {
            qtest_writew(qts, b + I2C_V2_IRQSTATUS,
                         I2C_STAT_RRDY | I2C_STAT_RDR | I2C_STAT_XRDY |
                         I2C_STAT_XDR | I2C_STAT_ARDY);
            return true;
        }
        if (stat & (I2C_STAT_RDR | I2C_STAT_RRDY)) {
            n = (stat & I2C_STAT_RDR) ? *buf_len : thr;
            while (n--) {
                *(*buf)++ = qtest_readw(qts, b + I2C_V2_DATA);
                (*buf_len)--;
            }
            qtest_writew(qts, b + I2C_V2_IRQSTATUS,
                         (stat & I2C_STAT_RDR) ? I2C_STAT_RDR : I2C_STAT_RRDY);
            continue;
        }
        if (stat & (I2C_STAT_XDR | I2C_STAT_XRDY)) {
            n = (stat & I2C_STAT_XDR) ? *buf_len : thr;
            while (n--) {
                qtest_writew(qts, b + I2C_V2_DATA, *(*buf)++);
                (*buf_len)--;
            }
            qtest_writew(qts, b + I2C_V2_IRQSTATUS,
                         (stat & I2C_STAT_XDR) ? I2C_STAT_XDR : I2C_STAT_XRDY);
            continue;
        }
    }
    g_assert_not_reached();
}

static int drv_fifo_xfer_msg(QTestState *qts, uint8_t addr, uint8_t *buf,
                             int len, bool rd, bool stop)
{
    uint64_t b = WKUP_I2C0_BASE;
    int thr = MIN(MAX(len, 1), DRV_FIFO_SIZE);
    int buf_len = len;
    uint8_t *p = buf;
    uint16_t w;
    int tries = 0;

    w = qtest_readw(qts, b + I2C_V2_BUF);
    if (rd) {
        w = (w & ~(0x3f << 8)) | ((thr - 1) << 8) | I2C_BUF_RXFIF_CLR;
    } else {
        w = (w & ~0x3f) | (thr - 1) | I2C_BUF_TXFIF_CLR;
    }
    qtest_writew(qts, b + I2C_V2_BUF, w);
    qtest_writew(qts, b + I2C_V2_SA, addr);
    qtest_writew(qts, b + I2C_V2_CNT, len);
    qtest_writew(qts, b + I2C_V2_BUF, qtest_readw(qts, b + I2C_V2_BUF) |
                 I2C_BUF_RXFIF_CLR | I2C_BUF_TXFIF_CLR);
    qtest_writew(qts, b + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT |
                 (rd ? 0 : I2C_CON_TRX) | (stop ? I2C_CON_STP : 0));
    while (!drv_fifo_xfer_data(qts, rd, &p, &buf_len, thr)) {
        g_assert_cmpint(++tries, <, 100);
    }
    return p - buf;
}

/* regmap_bulk_read(): the register pointer, a repeated start, len bytes */
static void drv_fifo_bulk_read(QTestState *qts, uint8_t reg, uint8_t *val,
                               int len)
{
    uint8_t guard[8];

    /* the ARDY that pmic_tx() leaves; i2c-omap acks its own */
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS, 0x7fff);
    g_assert_cmpint(drv_fifo_xfer_msg(qts, PMIC_ADDR, &reg, 1, false, false),
                    ==, 1);
    memset(val + len, 0xa5, sizeof(guard));
    memset(guard, 0xa5, sizeof(guard));
    g_assert_cmpint(drv_fifo_xfer_msg(qts, PMIC_ADDR, val, len, true, true),
                    ==, len);
    g_assert_cmpmem(val + len, sizeof(guard), guard, sizeof(guard));
}

static QTestState *drv_fifo_init(void)
{
    QTestState *qts = pmic_init_args("-machine pmic-rtc-running=on "
                                     "-rtc base=2026-12-31T23:59:30,"
                                     "clock=vm");

    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_IRQENABLE_SET,
                 I2C_STAT_AL | I2C_STAT_NACK | I2C_STAT_ARDY |
                 I2C_STAT_RRDY | I2C_STAT_XRDY | I2C_STAT_RDR |
                 I2C_STAT_XDR);
    return qts;
}

/* tps6594_rtc_read_alarm() and _read_time() over i2c-omap's FIFO path */
static void test_linux_fifo_read(void)
{
    QTestState *qts = drv_fifo_init();
    uint8_t w[7] = { ALARM_SECONDS, 0x30, 0x15, 0x08, 0x02, 0x03, 0x27 };
    uint8_t r[16];

    g_assert_true(pmic_tx(qts, PMIC_ADDR, w, 7, true));
    /* 1 to 6 bytes from ALARM_SECONDS, as regmap_bulk_read() asks */
    for (int len = 1; len <= 6; len++) {
        drv_fifo_bulk_read(qts, ALARM_SECONDS, r, len);
        g_assert_cmpmem(r, len, w + 1, len);
    }
    /* 7 registers from RTC_SECONDS, latched by GET_TIME */
    pmic_write1(qts, RTC_CTRL_1, 0x01);         /* STOP_RTC (running) */
    pmic_write1(qts, RTC_CTRL_1, 0x41);         /* GET_TIME latches */
    drv_fifo_bulk_read(qts, RTC_SECONDS, r, 7);
    g_assert_cmphex(r[1], ==, 0x59);
    g_assert_cmphex(r[2], ==, 0x23);
    g_assert_cmphex(r[5], ==, 0x26);
    qtest_quit(qts);
}

/* tps6594_rtc_set_alarm(): the register and 6 bytes in one message */
static void test_linux_fifo_write(void)
{
    QTestState *qts = drv_fifo_init();
    uint8_t w[7 + 8] = { ALARM_SECONDS, 0x30, 0x15, 0x08, 0x02, 0x03, 0x27 };
    uint8_t r[6];

    for (int len = 2; len <= 7; len++) {
        g_assert_cmpint(drv_fifo_xfer_msg(qts, PMIC_ADDR, w, len, false,
                                          true), ==, len);
    }
    pmic_read(qts, PMIC_ADDR, ALARM_SECONDS, r, 6);
    g_assert_cmpmem(r, 6, w + 1, 6);
    qtest_quit(qts);
}

/*
 * A byte left in the receive FIFO (a read the driver did not drain) is
 * dropped by I2C_BUF RXFIFO_CLR, which i2c-omap sets before each
 * message, and RRDY goes with it.
 */
static void test_rxfifo_clear(void)
{
    QTestState *qts = pmic_init();
    uint8_t reg = LDO1_VOUT;
    uint8_t val = 0xff;

    g_assert_true(pmic_tx(qts, PMIC_ADDR, &reg, 1, false));
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CNT, 1);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    g_assert_cmphex(qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                    I2C_STAT_RRDY, ==, I2C_STAT_RRDY);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_BUF, I2C_BUF_RXFIF_CLR);
    g_assert_cmphex(qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                    I2C_STAT_RRDY, ==, 0);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_IRQSTATUS, 0xffff);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_IRQENABLE_SET,
                 I2C_STAT_AL | I2C_STAT_NACK | I2C_STAT_ARDY |
                 I2C_STAT_RRDY | I2C_STAT_XRDY);
    reg = BUCK1_VOUT_1;
    drv_xfer_msg(qts, PMIC_ADDR, &reg, false, false);
    drv_xfer_msg(qts, PMIC_ADDR, &val, true, true);
    g_assert_cmphex(val, ==, 0x73);
    qtest_quit(qts);
}

static void raise_int(QTestState *qts, uint32_t v)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                           " 'path': '" PMIC_PATH "', 'property':"
                           " 'raise-int', 'value': %u } }", v);

    g_assert(qdict_haskey(rsp, "return"));
    qobject_unref(rsp);
}

/*
 * Data sheet 8.7.1.84 / 8.7.1.99: INT_TOP bit 7 is INT_FSM_ERR pending;
 * INT_FSM_ERR bits 7:4 sum WD_ERR_STATUS (page 4), INT_ESM,
 * INT_READBACK_ERR and INT_COMM_ERR, bits 3:0 are W1C.
 */
static void test_int_fsm_err(void)
{
    QTestState *qts = pmic_init();
    static const struct {
        uint32_t raise;
        uint8_t clear_reg, fsm;
    } leaf[] = {
        { 0x6a01, 0x6a, 0x10 },             /* INT_COMM_ERR -> COMM_ERR_INT */
        { 0x6b02, 0x6b, 0x20 },             /* INT_READBACK_ERR */
        { 0x6c08, 0x6c, 0x40 },             /* INT_ESM -> ESM_INT */
    };
    const uint8_t wd_clr1[2] = { WD_ERR_STATUS, 0x01 };
    const uint8_t wd_clr40[2] = { WD_ERR_STATUS, 0x40 };

    for (int i = 0; i < ARRAY_SIZE(leaf); i++) {
        raise_int(qts, leaf[i].raise);
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==,
                        leaf[i].fsm);
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x80);
        /* the summary bit is read-only */
        pmic_write1(qts, INT_FSM_ERR, 0xf0);
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==,
                        leaf[i].fsm);
        pmic_write1(qts, leaf[i].clear_reg, 0xff);
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0);
        g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    }

    /* WD_ERR_STATUS (page 4, I2C2 0x12) -> WD_INT; R/W1C there */
    raise_int(qts, 0x40800 | 0x41);
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, WD_ERR_STATUS), ==, 0x41);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0x80);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x80);
    g_assert_true(pmic_tx(qts, PMIC_WD_ADDR, wd_clr1, 2, true));
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, WD_ERR_STATUS), ==, 0x40);
    g_assert_true(pmic_tx(qts, PMIC_WD_ADDR, wd_clr40, 2, true));
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, WD_ERR_STATUS), ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);

    /* bits 3:0 latched, W1C */
    raise_int(qts, (INT_FSM_ERR << 8) | 0x0c);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0x0c);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x80);
    pmic_write1(qts, INT_FSM_ERR, 0x04);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0x08);
    pmic_write1(qts, INT_FSM_ERR, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    qtest_quit(qts);
}

/* Interrupt status is write-1-to-clear; INT_TOP sums the leaves. */
static void test_int_w1c(void)
{
    QTestState *qts = pmic_init();
    QDict *rsp;

    rsp = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                    " 'path': '" PMIC_PATH "', 'property': 'raise-int',"
                    " 'value': %u } }", (INT_ESM << 8) | 0x05);
    g_assert(qdict_haskey(rsp, "return"));
    qobject_unref(rsp);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x05);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x80);
    /* A written 0 changes nothing, a written 1 clears its bit. */
    pmic_write1(qts, INT_ESM, 0x02);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x05);
    pmic_write1(qts, INT_ESM, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x04);
    pmic_write1(qts, INT_ESM, 0x3f);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    /*
     * INT_TOP is read-only; with the interface CRC off (the NVM) the write
     * raises no COMM_ADR_ERR_INT (SLVSEA7B Table 8-6 note 5).
     */
    pmic_write1(qts, INT_TOP, 0xff);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x6a), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    qtest_quit(qts);
}

#define NS_PER_SEC 1000000000LL

/* Write the RTC calendar (stopped), BCD sec min hour day month year wday. */
static void rtc_write_time(QTestState *qts, const uint8_t *t)
{
    uint8_t w[8] = { RTC_SECONDS };

    memcpy(w + 1, t, 7);
    g_assert_true(pmic_tx(qts, PMIC_ADDR, w, 8, true));
}

/* As Linux's tps6594_rtc_read_time(): GET_TIME 0 then 1, bulk read. */
static void rtc_get_time(QTestState *qts, uint8_t ctrl, uint8_t *t)
{
    pmic_write1(qts, RTC_CTRL_1, ctrl & ~0x40);
    pmic_write1(qts, RTC_CTRL_1, ctrl | 0x40);
    pmic_read(qts, PMIC_ADDR, RTC_SECONDS, t, 7);
}

/*
 * The RTC counts QEMU's RTC clock (here the virtual clock, -rtc clock=vm)
 * while STOP_RTC is 1, holds while it is 0; GET_TIME latches.
 */
static void test_rtc_count(void)
{
    QTestState *qts = pmic_init_args("-rtc clock=vm");
    /* 2026-12-31 23:59:58, Thursday (4) */
    const uint8_t set[7] = { 0x58, 0x59, 0x23, 0x31, 0x12, 0x26, 4 };
    const uint8_t after3[7] = { 0x01, 0x00, 0x00, 0x01, 0x01, 0x27, 5 };
    uint8_t t[7];

    /* Reset: frozen, RUN 0, calendar 0. */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS), ==, 0x80);
    pmic_read(qts, PMIC_ADDR, RTC_SECONDS, t, 7);
    g_assert_cmphex(t[0] | t[1] | t[2] | t[3] | t[4] | t[5] | t[6], ==, 0);

    /* Set while frozen; it holds while frozen. */
    rtc_write_time(qts, set);
    qtest_clock_step(qts, 5 * NS_PER_SEC);
    rtc_get_time(qts, 0x00, t);
    g_assert_cmpmem(t, 7, set, 7);

    /* Start: 3 s later the year has rolled over, weekday Friday. */
    pmic_write1(qts, RTC_CTRL_1, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x02, ==, 0x02);
    qtest_clock_step(qts, 3 * NS_PER_SEC);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmpmem(t, 7, after3, 7);

    /* RTC_V_OPT 1: reads give the latch, which holds until re-latched. */
    pmic_write1(qts, RTC_CTRL_1, 0x81);
    pmic_write1(qts, RTC_CTRL_1, 0xc1);
    qtest_clock_step(qts, 10 * NS_PER_SEC);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_SECONDS), ==, 0x01);
    pmic_write1(qts, RTC_CTRL_1, 0xc1);     /* GET_TIME already 1: no latch */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_SECONDS), ==, 0x01);
    rtc_get_time(qts, 0x81, t);
    g_assert_cmphex(t[0], ==, 0x11);
    /* RTC_V_OPT 0: the live counter. */
    pmic_write1(qts, RTC_CTRL_1, 0x01);
    qtest_clock_step(qts, 2 * NS_PER_SEC);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_SECONDS), ==, 0x13);

    /* Stop: it holds, RUN 0. */
    pmic_write1(qts, RTC_CTRL_1, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x02, ==, 0);
    qtest_clock_step(qts, 30 * NS_PER_SEC);
    rtc_get_time(qts, 0x00, t);
    g_assert_cmphex(t[0], ==, 0x13);
    g_assert_cmphex(t[2], ==, 0x00);

    /* 12-hour mode: 00 h reads as 12 AM; 13 h as 1 PM. */
    pmic_write1(qts, RTC_CTRL_1, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_HOURS), ==, 0x12);
    pmic_write1(qts, RTC_HOURS, 0x81);      /* 1 PM */
    pmic_write1(qts, RTC_CTRL_1, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_HOURS), ==, 0x13);

    /* A field written while counting sets that field. */
    pmic_write1(qts, RTC_CTRL_1, 0x01);
    pmic_write1(qts, RTC_SECONDS, 0x40);
    qtest_clock_step(qts, 1 * NS_PER_SEC);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmphex(t[0], ==, 0x41);
    g_assert_cmphex(t[2], ==, 0x13);
    /*
     * ROUND_30S rounds to the closest minute at the next second and clears
     * itself then; until then it reads 1 (SLVSEA7B 8.3.10.2, RTC_CTRL_1).
     */
    pmic_write1(qts, RTC_CTRL_1, 0x03);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_CTRL_1), ==, 0x03);
    qtest_clock_step(qts, 1 * NS_PER_SEC);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_CTRL_1), ==, 0x01);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmphex(t[0], ==, 0x00);
    g_assert_cmphex(t[1], ==, 0x01);
    qtest_quit(qts);
}

/*
 * rtc-running (machine pmic-rtc-running=on, or -global): the RTC runs from
 * reset at QEMU's RTC time, -rtc base=, weekday from that date.
 */
static void rtc_running_check(const char *args)
{
    QTestState *qts = pmic_init_args(args);
    /* 2026-12-31 23:59:58 is a Thursday (4); 3 s later Friday 2027-01-01 */
    const uint8_t at0[7] = { 0x58, 0x59, 0x23, 0x31, 0x12, 0x26, 4 };
    const uint8_t after3[7] = { 0x01, 0x00, 0x00, 0x01, 0x01, 0x27, 5 };
    uint8_t t[7];

    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_CTRL_1), ==, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS), ==, 0x82);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmpmem(t, 7, at0, 7);
    qtest_clock_step(qts, 3 * NS_PER_SEC);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmpmem(t, 7, after3, 7);
    /*
     * A system reset is no power-on: the RTC domain (8.4.1.7) keeps
     * RTC_CTRL_1 (STOP_RTC, and GET_TIME as rtc_get_time left it) and the
     * RTC runs on at the same time.
     */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_CTRL_1), ==, 0x41);
    rtc_get_time(qts, 0x01, t);
    g_assert_cmpmem(t, 7, after3, 7);
    qtest_quit(qts);
}

/* ESM: MASK_ESM, ESM_MCU/ESM_SOC START and MODE_CFG (ESM_x_EN 0x40) */
#define MASK_ESM        0x59
#define ESM_START(x)    ((x) ? 0x98 : 0x8f)
#define ESM_MODE_CFG(x) (ESM_START(x) + 3)
#define NERR(x)         ((x) ? "nerr-soc" : "nerr-mcu")

/* Start ESM x (0 MCU, 1 SoC), delays 0, and pull its pin low. */
static void esm_force(QTestState *qts, int x)
{
    pmic_write1(qts, ESM_MODE_CFG(x), 0x40);
    pmic_write1(qts, ESM_START(x), 0x01);
    qtest_set_irq_in(qts, PMIC_PATH, NERR(x), 0, 0);
}

static void esm_release(QTestState *qts, int x)
{
    qtest_set_irq_in(qts, PMIC_PATH, NERR(x), 0, 1);
    pmic_write1(qts, INT_ESM, 0x3f);
}

static void esm_reset_wait(QTestState *qts)
{
    QDict *ev;

    qtest_clock_step(qts, 1000 * 1000);
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(ev, "data"), "reason"),
                    ==, "guest-reset");
    qobject_unref(ev);
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
}

/*
 * ESM_SOC's nRSTOUT_SOC is the SoC's PORz: a MAIN-domain reset
 * (docs/j784s4/blocks/clocks-reset-power/model.md), no machine reset; the PMIC
 * on WKUP_I2C0 is
 * kept, RESET_SRC_STAT reads PORZ_PIN. Clears that cause bit (W1C).
 */
#define RESET_SRC_STAT  0x43000050
#define PORZ_PIN        0x800

static void esm_soc_main_reset_wait(QTestState *qts)
{
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, PORZ_PIN);
    qtest_writel(qts, RESET_SRC_STAT, PORZ_PIN);
}

/*
 * SLVSEA7B Table 8-6: ESM_SOC_RST pulls nRSTOUT_SOC low only (200 us here,
 * SLVUCI2A 5.3.4), ESM_MCU_RST nRSTOUT and nRSTOUT_SOC. nrstout-soc is
 * intercepted (qtest takes one named list per device), so the EVM sees
 * only nRSTOUT: no machine reset after the ESM_SOC error (PIN_INT and
 * FAIL_INT, LDOVINT bits, still set), one after the ESM_MCU error.
 */
static void test_esm_reset_pins(void)
{
    QTestState *qts = pmic_init();

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    pmic_write1(qts, MASK_ESM, 0x00);
    esm_force(qts, 1);
    qtest_clock_step(qts, 20 * 1000);   /* 15 us deglitch, delays 0 */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x07);
    qtest_clock_step(qts, 200 * 1000);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x07);
    esm_release(qts, 1);
    esm_force(qts, 0);                  /* nRSTOUT: the EVM resets */
    esm_reset_wait(qts);
    /*
     * The machine reset is the PMIC's own (its nRSTOUT low, ACTIVE_TO_WARM,
     * SLVUCI2A 5.3.3): the PMIC keeps its registers (8.4.1.7: LDOVINT
     * registers live until LP_STANDBY or BACKUP).
     */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x38);
    qtest_quit(qts);
}

/*
 * Through the EVM's wiring ESM_SOC_RST is a PORz (MAIN only, the PMIC
 * untouched) and ESM_MCU_RST a machine reset; ESM_x_RST_INT (LDOVRTC,
 * 8.4.1.7) and SCRATCH_PAD_REG_1 read back after it, the machine reset
 * resets the LDOVINT bits (PIN_INT, FAIL_INT, MASK_ESM). With ESM_x_RST_MASK set
 * the reset still happens, RST_INT is not set (the mask is the
 * interrupt's only). A new QEMU (power-on) reads them 0 (/tps6594/id).
 */
static void test_esm_reset_cause(void)
{
    QTestState *qts = pmic_init();

    pmic_write1(qts, SCRATCH_PAD_1, 0x5a);
    pmic_write1(qts, MASK_ESM, 0x00);
    esm_force(qts, 1);
    esm_soc_main_reset_wait(qts);
    /* RST_INT, and PIN_INT and FAIL_INT: no machine reset clears them */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x07);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, SCRATCH_PAD_1), ==, 0x5a);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 1);

    esm_force(qts, 0);
    esm_reset_wait(qts);
    /* the PMIC's own reset keeps its registers: SOC and MCU bits */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x3f);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);

    pmic_write1(qts, INT_ESM, 0x3f);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x00);
    pmic_write1(qts, MASK_ESM, 0x24);   /* both RST masks */
    /*
     * The ESM_MCU error holds nRSTOUT and nRSTOUT_SOC low for 2 ms, and
     * esm_reset_wait() stepped 1 ms: let both rise first, so the next
     * ESM_SOC error gives PORz a falling edge of its own. (The machine
     * reset drops the MAIN reset that the ESM_MCU error's PORz had
     * scheduled, ti_j784s4_reset_hold(): no PORZ_PIN is left from it.)
     */
    qtest_clock_step(qts, 2 * 1000 * 1000);
    esm_force(qts, 1);
    esm_soc_main_reset_wait(qts);       /* the PORz comes all the same */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x03);
    /* neither a PORz nor the PMIC's own warm reset resets the PMIC */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, MASK_ESM), ==, 0x24);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 1);
    esm_force(qts, 0);
    esm_reset_wait(qts);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x1b);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, MASK_ESM), ==, 0x24);
    /* a monitor reset (pins high) resets the LDOVINT registers */
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);
    qtest_clock_step(qts, 3 * 1000 * 1000);     /* nRSTOUT released */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, MASK_ESM), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x00);

    /* a monitor reset keeps them too: only QEMU's start is a power-on */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, SCRATCH_PAD_1), ==, 0x5a);
    qtest_quit(qts);
}

static void test_rtc_running(void)
{
    rtc_running_check("-machine pmic-rtc-running=on "
                      "-rtc base=2026-12-31T23:59:58,clock=vm");
    rtc_running_check("-global tps6594.rtc-running=on "
                      "-rtc base=2026-12-31T23:59:58,clock=vm");
}

/* Alarm and periodic interrupt registers are stored and read back. */
static void test_rtc_alarm_regs(void)
{
    QTestState *qts = pmic_init();
    uint8_t w[7] = { ALARM_SECONDS, 0x30, 0x15, 0x08, 0x02, 0x03, 0x27 };
    uint8_t r[6];

    g_assert_true(pmic_tx(qts, PMIC_ADDR, w, 7, true));
    pmic_read(qts, PMIC_ADDR, ALARM_SECONDS, r, 6);
    g_assert_cmpmem(r, 6, w + 1, 6);
    pmic_write1(qts, RTC_INTERRUPTS, 0x0d);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_INTERRUPTS), ==, 0x0d);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0);
    qtest_quit(qts);
}

/*
 * Pages 2 and 3 (trim, PFSM SRAM) answer at I2C1_ID + 2, + 3 (SLVSEA7B
 * 8.6.1: each page has its own device address); 0x47 does not.
 */
static void test_absent_pages(void)
{
    QTestState *qts = pmic_init();
    uint8_t reg = 0;

    g_assert_true(pmic_tx(qts, PMIC_ADDR + 2, &reg, 1, true));
    g_assert_true(pmic_tx(qts, PMIC_ADDR + 3, &reg, 1, true));
    g_assert_false(pmic_tx(qts, PMIC_ADDR - 1, &reg, 1, true));
    /* page 4 is I2C2's (SLVSEA7B 8.5): not at address + 4 on I2C1 */
    g_assert_false(pmic_tx(qts, PMIC_ADDR + 4, &reg, 1, true));
    qtest_quit(qts);
}

/*
 * ENABLE_DRV_STAT bits 2:0 are the NRSTOUT_SOC, NRSTOUT and EN_DRV
 * pin levels (SLVSEA7B 8.7.1.123; 0x0e after reset: both reset pins high,
 * FORCE_EN_DRV_LOW 1 holds EN_DRV low); ESM_SOC_ENDRV (MODE_CFG bit 5)
 * clears ENABLE_DRV when delay-1 elapses (8.3.12.1.1 step 4), and
 * NRSTOUT_SOC_IN reads 0 while the ESM holds the pin low.
 */
static void test_esm_endrv_drv_stat(void)
{
    QTestState *qts = pmic_init();

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    /* after TO_ACTIVE FORCE_EN_DRV_LOW is 0 (SLVUCI2A 5.3.8) */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82), ==, 0x06);
    /* WD_EN (NVM 1): no ENABLE_DRV in the Long Window (8.7.1.193) */
    pmic_write1(qts, 0x80, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x80), ==, 0x00);
    pmic_write1_at(qts, PMIC_WD_ADDR, 0x09, 0xbf); /* WD_EN 0 */
    pmic_write1(qts, 0x80, 0x01);                   /* ENABLE_DRV */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x80), ==, 0x01);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82), ==, 0x07);
    /* FORCE_EN_DRV_LOW and bits 2:0 are read-only for I2C (8.7.1.123) */
    pmic_write1(qts, 0x82, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82), ==, 0x07);
    pmic_write1(qts, MASK_ESM, 0x00);
    pmic_write1(qts, ESM_MODE_CFG(1), 0x60);        /* EN, ENDRV */
    pmic_write1(qts, ESM_START(1), 0x01);
    qtest_set_irq_in(qts, PMIC_PATH, NERR(1), 0, 0);
    qtest_clock_step(qts, 20 * 1000);   /* 15 us deglitch, delays 0 */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x80), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82), ==, 0x02);
    qtest_clock_step(qts, 200 * 1000);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82), ==, 0x06);
    qtest_quit(qts);
}

static int count_in(const char *text, const char *what)
{
    int n = 0;

    for (const char *p = text; (p = strstr(p, what)); p++) {
        n++;
    }
    return n;
}

/*
 * Plain registers follow SLVSEA7B 8.7 field by field (the table
 * generated into hw/misc/tps6594-regs.c.inc): a stub register is stored
 * and logged once under -d unimp; read-only (type R) fields keep their
 * value; reserved offsets ignore writes; page 4 resets from 8.7.1.186-194.
 */
static void test_stub_access(void)
{
    g_autofree char *dir = g_dir_make_tmp("tps6594-XXXXXX", NULL);
    g_autofree char *log = g_strdup_printf("%s/qemu.log", dir);
    g_autofree char *args = g_strdup_printf("-d unimp,guest_errors -D %s",
                                            log);
    g_autofree char *text = NULL;
    QTestState *qts;

    g_assert(dir);
    qts = pmic_init_args(args);
    pmic_write1(qts, 0x0e, 0x50);                   /* BUCK1_VOUT_1 */
    pmic_write1(qts, 0x0e, 0x51);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x0e), ==, 0x51);
    pmic_write1(qts, 0x97, 0x1f);                   /* ESM_MCU_ERR_CNT: R */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x97), ==, 0x00);
    pmic_write1(qts, 0x21, 0x5a);                   /* reserved */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x21), ==, 0x00);
    pmic_write1(qts, 0xc9, 0x5a);                   /* SCRATCH_PAD_REG_1 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xc9), ==, 0x5a);
    /* page 4: resets, WD_QUESTION_ANSW_CNT bits 5:0 read only */
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, 0x02), ==, 0x30);
    /* WD_FIRST_OK 0 in the Long Window (Figure 8-27; reset value 20h) */
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, 0x0a), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, 0x09), ==, 0xff);
    pmic_write1_at(qts, PMIC_WD_ADDR, 0x02, 0xc0);   /* 7:6 reserved R */
    g_assert_cmphex(pmic_read1(qts, PMIC_WD_ADDR, 0x02), ==, 0x30);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    g_assert_cmpint(count_in(text, "BUCK1_VOUT_1 (page 0, 0x0e)"), ==, 1);
    /* the Q&A watchdog is modelled: no unimp line, fields 5:0 are R */
    g_assert_cmpint(count_in(text, "WD_QUESTION_ANSW_CNT (page 4"), ==, 0);
    g_assert_cmpint(count_in(text, "WD_QUESTION_ANSW_CNT: read-only bits"),
                    ==, 1);
    /* type R as a whole, reserved bits 7:5 too (SLVSEA7B 8.7.1) */
    g_assert_cmpint(count_in(text, "to read-only register 0x97"), ==, 1);
    g_assert_cmpint(count_in(text, "reserved register 0x21"), ==, 1);
    g_assert_cmpint(count_in(text, "SCRATCH_PAD_REG_1 ("), ==, 0);
    unlink(log);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/* ---- behaviour (implementer's tests, SLVSEA7B / SLVUCI2A) ---- */

static void pmic_fault(QTestState *qts, const char *f)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                           " 'path': '" PMIC_PATH "', 'property': 'fault',"
                           " 'value': %s } }", f);

    g_assert(qdict_haskey(rsp, "return"));
    qobject_unref(rsp);
}

static char *pmic_state(QTestState *qts)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                           " 'path': '" PMIC_PATH "', 'property':"
                           " 'fsm-state' } }");
    char *v = g_strdup(qdict_get_str(rsp, "return"));

    qobject_unref(rsp);
    return v;
}

#define assert_state(qts, want) do {                    \
        g_autofree char *st_ = pmic_state(qts);         \
        g_assert_cmpstr(st_, ==, want);                 \
    } while (0)

static void pmic_reconnect(QTestState *qts)
{
    qtest_writew(qts, WKUP_I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, WKUP_I2C0_BASE + I2C_V2_SYSS);
}

/*
 * 8.3.9 masks and Table 8-6 live status: a masked event sets no bit; an
 * interrupt whose condition is active (TWARN, live STAT_MISC bit) is not
 * cleared by W1C until the condition goes; nINT follows INT_TOP.
 */
static void test_int_masks_live(void)
{
    QTestState *qts = pmic_init();

    pmic_write1(qts, 0x53, 0x08);               /* MASK_MISC TWARN_MASK */
    pmic_fault(qts, "twarn=1");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x74), ==, 0x08);   /* STAT */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x66), ==, 0x00);   /* INT */
    pmic_fault(qts, "twarn=0");
    pmic_write1(qts, 0x53, 0x00);
    pmic_fault(qts, "twarn=1");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x66), ==, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x10);
    pmic_write1(qts, 0x66, 0x08);               /* W1C while active */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x66), ==, 0x08);
    pmic_fault(qts, "twarn=0");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x74), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x66), ==, 0x08);   /* latched */
    pmic_write1(qts, 0x66, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x66), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x00);
    qtest_quit(qts);
}

/*
 * 8.4.1.3.1, SLVUCI2A Table 4-7: LDO3 (SOC rail group, VMON_EN from the
 * NVM) undervoltage -> SOC_RAIL_TRIG 2, MCU power error: MCU_PWR_ERR_INT,
 * SAFE_RECOVERY (all rails off, both reset pins low: the EVM resets),
 * then, the fault gone, INIT and back to ACTIVE with RECOV_CNT 1.
 */
static void test_fault_safe_recovery(void)
{
    QTestState *qts = pmic_init();

    pmic_fault(qts, "ldo3-uv=1");
    qtest_qmp_eventwait(qts, "RESET");
    pmic_reconnect(qts);
    assert_state(qts, "SAFE_RECOVERY");
    qtest_clock_step(qts, 10 * 1000 * 1000);    /* TO_SAFE_ORDERLY's rails */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x61), ==, 0x02);   /* UV */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x71), ==, 0x02);   /* STAT */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_FSM_ERR), ==, 0x04);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x1f) & 1, ==, 0);  /* LDO3 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x04) & 1, ==, 0);  /* BUCK1 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82) & 0x0f, ==, 0x08);
    qtest_clock_step(qts, 100 * 1000 * 1000);   /* still active: stays */
    assert_state(qts, "SAFE_RECOVERY");
    pmic_fault(qts, "ldo3-uv=0");
    qtest_clock_step(qts, 100 * 1000 * 1000);
    assert_state(qts, "ACTIVE");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x83), ==, 0x01);   /* RECOV */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x04) & 1, ==, 1);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x82) & 0x0f, ==, 0x06);
    /* INIT reloaded the LDOVINT registers: the interrupt is gone */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x61), ==, 0x00);
    pmic_write1(qts, 0x84, 0x1f);               /* RECOV_CNT_CLR */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x83), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x84), ==, 0x0f);
    qtest_quit(qts);
}

/*
 * SLVUCI2A Table 5-1 / Figure 5-1 NSLEEP triggers: B (NSLEEP1 low) ->
 * MCU ONLY (SOC rail group off, nRSTOUT_SOC low), A -> ACTIVE, C/D ->
 * RETENTION (all off but BUCK12 with I2C_7, GPIO6 EN_DDR_RET high).
 */
static void test_fsm_nsleep(void)
{
    QTestState *qts = pmic_init();

    pmic_write1(qts, 0x86, 0x03);               /* as TI's Linux does */
    assert_state(qts, "ACTIVE");
    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    pmic_write1(qts, 0x86, 0x02);               /* NSLEEP1 low */
    assert_state(qts, "MCU_ONLY");
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, SEQ_NS);              /* TO_MCU, Figure 5-10 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x08) & 1, ==, 0);  /* BUCK3 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x1f) & 1, ==, 0);  /* LDO3 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x0c) & 1, ==, 1);  /* BUCK5 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x1d) & 1, ==, 1);  /* LDO1 */
    pmic_write1(qts, 0x86, 0x03);
    assert_state(qts, "ACTIVE");
    qtest_clock_step(qts, SEQ_NS);              /* nRSTOUT_SOC at 13 ms */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x08) & 1, ==, 1);
    pmic_write1(qts, 0x85, 0x80);               /* I2C_7: DDR retention */
    /*
     * GPIO4 (LP_WKUP1, the EVM's wake) wakes only on an unmasked edge
     * (SLVSEA7B 8.4.1.2.4.4); the NVM masks its falling edge
     * (MASK_GPIO1_8_FALL 0Ch): unmask it, as the board's suspend does.
     */
    pmic_write1(qts, 0x4f, 0x04);
    pmic_write1(qts, 0x86, 0x01);               /* NSLEEP2 low: C */
    /*
     * RETENTION: "the MCU is powered off" (SLVUCI2A 6.2.3), the SoC has
     * no power and cannot write NSLEEP: the machine is suspended until
     * the PMIC is woken (the EVM's button on LP_WKUP1, QMP
     * system_wakeup); that wake is the SoC's power-on.
     */
    qtest_clock_step(qts, SEQ_NS);
    qtest_qmp_eventwait(qts, "SUSPEND");        /* the SoC unpowered */
    pmic_reconnect(qts);
    assert_state(qts, "RETENTION");
    qtest_clock_step(qts, SEQ_NS);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x04) & 1, ==, 1);  /* BUCK1 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x0c) & 1, ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x3f) & 0x20, ==, 0x20);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_wakeup' }");
    qtest_qmp_eventwait(qts, "RESET");          /* the SoC's power-on */
    pmic_reconnect(qts);
    assert_state(qts, "ACTIVE");
    qtest_clock_step(qts, SEQ_NS);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x81) & 3, ==, 3);
    qtest_quit(qts);
}

/*
 * Table 5-1 23 and note 8: TRIGGER_I2C_0 is blocked while NSLEEP1/2 are
 * high and unmasked; with both masks it is an OFF request: STANDBY, every
 * rail off, the EVM powers off (the machine suspends until the PMIC wakes);
 * the ENABLE pin going high is an ON request back to ACTIVE.
 */
static void test_fsm_standby(void)
{
    QTestState *qts = pmic_init_args("-no-shutdown");

    pmic_write1(qts, 0x86, 0x03);
    pmic_write1(qts, 0x85, 0x01);
    assert_state(qts, "ACTIVE");
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x85), ==, 0x00);
    pmic_write1(qts, 0x7d, 0xc0);               /* NSLEEP1/2_MASK */
    pmic_write1(qts, 0x85, 0x01);
    qtest_clock_step(qts, SEQ_NS);              /* TO_STANDBY: 3.5 ms */
    qtest_qmp_eventwait(qts, "SUSPEND");        /* the board waits, off */
    assert_state(qts, "STANDBY");
    qtest_set_irq_in(qts, PMIC_PATH, "enable", 0, 0);
    qtest_set_irq_in(qts, PMIC_PATH, "enable", 0, 1);
    assert_state(qts, "ACTIVE");
    qtest_quit(qts);
}

/* page 4 */
#define WD_ANSWER       0x01
#define WD_QA_CNT       0x02
#define WD_WIN1         0x03
#define WD_WIN2         0x04
#define WD_MODE         0x06
#define WD_THR          0x09
#define WD_FAIL_CNT     0x0a
/*
 * Page 4's address: I2C2_ID while GPIO1/GPIO2 are SCL/SDA_I2C2 (the NVM's),
 * else I2C1 address + 4: "I2C2 interface becomes the dedicated interface
 * for the Q&A Watchdog" only with the pins so (SLVSEA7B 8.5).
 */
static uint8_t wd_addr = PMIC_WD_ADDR;
#define WD(qts, r, v)   pmic_write1_at(qts, wd_addr, r, v)
#define WDR(qts, r)     pmic_read1(qts, wd_addr, r)

static void wd_pulse(QTestState *qts)
{
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 1, 1);     /* GPIO2 */
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 1, 0);
}

/*
 * 8.3.11.2-8.3.11.6 trigger mode: the EVM's DISABLE_WDOG strap holds the
 * Long Window (WD_PWRHOLD); cleared, a TRIG_WDOG pulse (GPIO2 SEL 1)
 * starts the sequences: a trigger in Window-1 is bad (WD_TRIG_EARLY), in
 * Window-2 good, none a time-out; WD_FAIL_CNT above WD_FAIL_TH sets
 * WD_FAIL_INT, above WD_FAIL_TH + WD_RST_TH WD_RST_INT and a warm reset.
 * The configuration is locked outside the Long Window.
 */
static void test_wd_trigger(void)
{
    QTestState *qts = pmic_init();

    g_assert_cmphex(WDR(qts, WD_MODE), ==, 0x06);       /* PWRHOLD, Q&A */
    pmic_write1(qts, 0x32, 0x20);               /* GPIO2 TRIG_WDOG */
    wd_addr = PMIC_ADDR + 4;                    /* no I2C2: page 4 on I2C1 */
    WD(qts, WD_WIN1, 9);                        /* 5.5 ms */
    WD(qts, WD_WIN2, 9);
    WD(qts, WD_THR, 0xc2);                      /* RST_EN, EN, 0, 2 */
    WD(qts, WD_MODE, 0x00);                     /* trigger mode, no hold */
    wd_pulse(qts);                              /* out of the Long Window */
    qtest_clock_step(qts, 1000 * 1000);
    wd_pulse(qts);                              /* Window-1: bad */
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x44);  /* FAIL, EARLY */
    g_assert_cmphex(WDR(qts, WD_FAIL_CNT) & 0x0f, ==, 1);
    WD(qts, WD_WIN1, 0x20);                     /* locked: ignored */
    g_assert_cmphex(WDR(qts, WD_WIN1), ==, 9);
    WD(qts, WD_ERR_STATUS, 0xff);
    qtest_clock_step(qts, 6 * 1000 * 1000);     /* into Window-2 */
    wd_pulse(qts);                              /* good */
    g_assert_cmphex(WDR(qts, WD_FAIL_CNT) & 0x2f, ==, 0x20);   /* FIRST_OK */
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x00);
    qtest_clock_step(qts, 12 * 1000 * 1000);    /* no trigger: time-out */
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x42);
    qtest_clock_step(qts, 11 * 1000 * 1000);
    qtest_clock_step(qts, 11 * 1000 * 1000);    /* cnt 3 > 0 + 2: reset */
    qtest_qmp_eventwait(qts, "RESET");
    pmic_reconnect(qts);
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS) & 0x80, ==, 0x80);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x83), ==, 0x01);
    wd_addr = PMIC_WD_ADDR;
    qtest_quit(qts);
}

/*
 * 8.3.11.8 Q&A: four WD_ANSWER writes leave the Long Window; question 0
 * answered with Table 8-9's FF 0F F0 (Window-1) and 00 (Window-2) is a
 * good event and the next question is generated; a wrong byte is
 * WD_ANSW_ERR, Answer-0 in Window-1 WD_ANSW_EARLY.
 */
static void test_wd_qa(void)
{
    QTestState *qts = pmic_init();
    static const uint8_t a0[4] = { 0xff, 0x0f, 0xf0, 0x00 };

    WD(qts, WD_WIN1, 9);
    WD(qts, WD_WIN2, 9);
    WD(qts, WD_MODE, 0x02);                     /* Q&A, no hold */
    for (int i = 0; i < 4; i++) {
        WD(qts, WD_ANSWER, 0);
    }
    g_assert_cmphex(WDR(qts, WD_QA_CNT), ==, 0x30);  /* Answer-3, Q 0 */
    WD(qts, WD_ANSWER, a0[0]);
    g_assert_cmphex(WDR(qts, WD_QA_CNT), ==, 0x20);
    WD(qts, WD_ANSWER, a0[1]);
    WD(qts, WD_ANSWER, a0[2]);
    qtest_clock_step(qts, 6 * 1000 * 1000);     /* Window-2 */
    WD(qts, WD_ANSWER, a0[3]);
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x00);
    g_assert_cmphex(WDR(qts, WD_FAIL_CNT) & 0x0f, ==, 0);
    g_assert_cmphex(WDR(qts, WD_QA_CNT), ==, 0x34);  /* question 4 */
    WD(qts, WD_ANSWER, 0x00);                   /* wrong Answer-3 */
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x20);
    g_assert_cmphex(WDR(qts, WD_FAIL_CNT) & 0x40, ==, 0x40);   /* BAD */
    WD(qts, WD_ANSWER, 0x85);
    WD(qts, WD_ANSWER, 0x7a);
    WD(qts, WD_ANSWER, 0x8a);                   /* all four in Window-1 */
    g_assert_cmphex(WDR(qts, WD_ERR_STATUS), ==, 0x28);
    g_assert_cmphex(WDR(qts, WD_FAIL_CNT) & 0x4f, ==, 0x01);
    g_assert_cmphex(WDR(qts, WD_QA_CNT), ==, 0x34);  /* no new question */
    qtest_quit(qts);
}

/*
 * 8.3.7 GPIOs: an output reads back its GPIO_OUT and drives the "gpio"
 * line; an input reads the applied level or its pull; edges set
 * INT_GPIO1_8 / INT_GPIO per MASK_GPIO*_RISE/FALL (NVM: GPIO10 falling
 * only).
 */
static void test_gpio(void)
{
    QTestState *qts = pmic_init();

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "gpio-out");
    pmic_write1(qts, 0x3d, 0x10);               /* GPIO5 (output) high */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x3f) & 0x10, ==, 0x10);
    g_assert_true(qtest_get_irq(qts, 4));
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x3f) & 0x80, ==, 0);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 1);     /* GPIO8 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x3f) & 0x80, ==, 0x80);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x64), ==, 0); /* masked */
    pmic_write1(qts, 0x50, 0x7f);               /* GPIO8 rise unmasked */
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 0);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 1);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x64), ==, 0x80);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x63), ==, 0x08);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP), ==, 0x04);
    pmic_write1(qts, 0x64, 0x80);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 9, 1);     /* GPIO10 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x63), ==, 0x00);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 9, 0);     /* falling */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x63), ==, 0x02);
    /* GPIO9 DISABLE_WDOG (EVM strap high), GPIO11 nRSTOUT_SOC, NPWRON_IN */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x40) & 0x0f, ==, 0x0d);
    qtest_quit(qts);
}

/*
 * 8.3.10.4: with IT_ALARM the calendar reaching the ALARM registers sets
 * RTC_STATUS ALARM and INT_STARTUP RTC_INT; IT_TIMER (EVERY 0) TIMER each
 * second; RTC_INT clears with them.
 */
static void test_rtc_alarm_irq(void)
{
    QTestState *qts = pmic_init_args("-rtc clock=vm");
    const uint8_t t0[7] = { 0x10, 0x20, 0x08, 0x15, 0x06, 0x26, 1 };
    uint8_t b[8] = { RTC_SECONDS };

    memcpy(b + 1, t0, 7);
    g_assert_true(pmic_tx(qts, PMIC_ADDR, b, 8, true));
    b[0] = ALARM_SECONDS;
    b[1] = 0x12;                                /* two seconds later */
    g_assert_true(pmic_tx(qts, PMIC_ADDR, b, 7, true));
    pmic_write1(qts, RTC_CTRL_1, 0x01);         /* run */
    pmic_write1(qts, RTC_INTERRUPTS, 0x08);     /* IT_ALARM */
    qtest_clock_step(qts, 1100 * 1000 * 1000);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x40, ==, 0);
    qtest_clock_step(qts, 1100 * 1000 * 1000);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x60, ==, 0x40);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x65) & 0x04, ==, 0x04);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP) & 0x08, ==, 0x08);
    pmic_write1(qts, RTC_STATUS, 0x40);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x65) & 0x04, ==, 0);
    pmic_write1(qts, RTC_INTERRUPTS, 0x04);     /* IT_TIMER every second */
    qtest_clock_step(qts, 1100 * 1000 * 1000);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x20, ==, 0x20);
    qtest_quit(qts);
}

/*
 * 8.3.12.1.2 ESM PWM mode: pulses inside HMIN..HMAX / LMIN..LMAX are
 * good; a level held past HMAX a bad event (+2) each time; ERR_CNT above
 * ESM_SOC_ERR_CNT_TH is the ESM error (ESM_SOC_PIN_INT).
 */
static void test_esm_pwm(void)
{
    QTestState *qts = pmic_init();

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    pmic_write1(qts, 0x99, 0x10);               /* DELAY1 32 ms */
    pmic_write1(qts, 0x9b, 0xc1);               /* PWM, EN, TH 1 */
    pmic_write1(qts, 0x9c, 19);                 /* HMAX 300 us */
    pmic_write1(qts, 0x9d, 4);                  /* HMIN 75 us */
    pmic_write1(qts, 0x9e, 19);                 /* LMAX */
    pmic_write1(qts, 0x9f, 4);                  /* LMIN */
    pmic_write1(qts, 0x98, 0x01);
    for (int i = 0; i < 6; i++) {
        qtest_clock_step(qts, 150 * 1000);
        qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, i & 1);
    }
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xa0), ==, 0);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 1);
    qtest_clock_step(qts, 320 * 1000);          /* past HMAX: +2 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xa0), ==, 2);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_ESM), ==, 0x01);
    pmic_write1(qts, 0x9b, 0x00);               /* locked while started */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x9b), ==, 0xc1);
    pmic_write1(qts, 0x98, 0x00);               /* stop: counter cleared */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xa0), ==, 0);
    qtest_quit(qts);
}

/*
 * 8.6.4.2 REGISTER_LOCK: anything but 0x9b locks the page 0 user
 * registers (not the interrupt and ESM ones); a locked or read-only write
 * is dropped, without COMM_ADR_ERR_INT while the interface CRC is off
 * (Table 8-6 note 5); the lock reads 1 / 0.
 */
static void test_register_lock(void)
{
    QTestState *qts = pmic_init();

    pmic_write1(qts, 0xa1, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xa1), ==, 0x01);
    pmic_write1(qts, 0xc9, 0x77);               /* SCRATCH_PAD_REG_1 */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xc9), ==, 0x00);
    /* CRC off: no COMM_ADR_ERR_INT (SLVSEA7B Table 8-6 note 5) */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x6a), ==, 0x00);
    pmic_write1(qts, 0x6a, 0x08);               /* interrupts not locked */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x6a), ==, 0x00);
    pmic_write1(qts, 0xa1, 0x9b);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xa1), ==, 0x00);
    pmic_write1(qts, 0xc9, 0x77);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0xc9), ==, 0x77);
    pmic_write1(qts, 0x6d, 0x01);               /* STAT_BUCK1_2: R */
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x6d), ==, 0x00);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, 0x6a), ==, 0x00);
    qtest_quit(qts);
}

/*
 * The sleep area (21): suspend-to-RAM (SLVUCI2A Table 5-1: NSLEEP2 low ->
 * RETENTION) and the RTC alarm (8.7.1.164-173): at the alarm time
 * RTC_STATUS ALARM, INT_STARTUP RTC_INT (INT_TOP bit 3) and nINT; the
 * alarm is an ON request (SLVUCI2A Table 5-1 15, 6.2.3) and the FSM goes
 * back to ACTIVE; ALARM W1C clears RTC_INT.
 */
static void test_pfsm_rtc_alarm(void)
{
    QTestState *qts = pmic_init_args("-rtc clock=vm");
    const uint8_t set[7] = { 0x10, 0x00, 0x00, 0x01, 0x01, 0x27, 5 };
    uint8_t w[7] = { ALARM_SECONDS, 0x13, 0x00, 0x00, 0x01, 0x01, 0x27 };

    rtc_write_time(qts, set);
    pmic_write1(qts, RTC_CTRL_1, 0x01);
    g_assert_true(pmic_tx(qts, PMIC_ADDR, w, 7, true));
    pmic_write1(qts, RTC_INTERRUPTS, 0x08);         /* IT_ALARM */
    assert_state(qts, "ACTIVE");
    pmic_write1(qts, 0x85, 0x80);                   /* DDR retention */
    pmic_write1(qts, 0x86, 0x03);
    pmic_write1(qts, 0x86, 0x02);                   /* NSLEEP1 low */
    assert_state(qts, "MCU_ONLY");
    /* TO_MCU runs 16.5 ms; NSLEEP x0 is taken after it (Table 5-1) */
    qtest_clock_step(qts, SEQ_NS);
    pmic_write1(qts, 0x86, 0x00);
    /* RETENTION: the SoC is off, the machine suspended (SLVUCI2A 6.2.3) */
    qtest_qmp_eventwait(qts, "SUSPEND");
    assert_state(qts, "RETENTION");
    qtest_clock_step(qts, SEQ_NS);
    qtest_clock_step(qts, 2 * NS_PER_SEC);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x40, ==, 0);
    assert_state(qts, "RETENTION");
    qtest_clock_step(qts, 2 * NS_PER_SEC);
    /* the alarm's wake: the SoC's power-on */
    qtest_qmp_eventwait(qts, "RESET");
    pmic_reconnect(qts);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, RTC_STATUS) & 0x40, ==, 0x40);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP) & 0x08, ==, 0x08);
    assert_state(qts, "ACTIVE");
    pmic_write1(qts, RTC_STATUS, 0x40);
    g_assert_cmphex(pmic_read1(qts, PMIC_ADDR, INT_TOP) & 0x08, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/tps6594/id", test_id);
    qtest_add_func("/tps6594/write-read", test_write_read);
    qtest_add_func("/tps6594/nvm-defaults", test_nvm_defaults);
    qtest_add_func("/tps6594/int-w1c", test_int_w1c);
    qtest_add_func("/tps6594/int-fsm-err", test_int_fsm_err);
    qtest_add_func("/tps6594/absent-pages", test_absent_pages);
    qtest_add_func("/tps6594/linux-regmap-reads", test_linux_regmap_reads);
    qtest_add_func("/tps6594/rxfifo-clear", test_rxfifo_clear);
    qtest_add_func("/tps6594/linux-fifo-read", test_linux_fifo_read);
    qtest_add_func("/tps6594/linux-fifo-write", test_linux_fifo_write);
    qtest_add_func("/tps6594/rtc-count", test_rtc_count);
    qtest_add_func("/tps6594/rtc-alarm-regs", test_rtc_alarm_regs);
    qtest_add_func("/tps6594/rtc-running", test_rtc_running);
    qtest_add_func("/tps6594/esm-reset-pins", test_esm_reset_pins);
    qtest_add_func("/tps6594/stub-access", test_stub_access);
    qtest_add_func("/tps6594/esm-endrv-drv-stat", test_esm_endrv_drv_stat);
    qtest_add_func("/tps6594/esm-reset-cause", test_esm_reset_cause);
    qtest_add_func("/tps6594/int-masks-live", test_int_masks_live);
    qtest_add_func("/tps6594/fault-safe-recovery", test_fault_safe_recovery);
    qtest_add_func("/tps6594/fsm-nsleep", test_fsm_nsleep);
    qtest_add_func("/tps6594/fsm-standby", test_fsm_standby);
    qtest_add_func("/tps6594/wd-trigger", test_wd_trigger);
    qtest_add_func("/tps6594/wd-qa", test_wd_qa);
    qtest_add_func("/tps6594/gpio", test_gpio);
    qtest_add_func("/tps6594/rtc-alarm-irq", test_rtc_alarm_irq);
    qtest_add_func("/tps6594/esm-pwm", test_esm_pwm);
    qtest_add_func("/tps6594/register-lock", test_register_lock);
    qtest_add_func("/tps6594/pfsm-rtc-alarm", test_pfsm_rtc_alarm);
    return g_test_run();
}
