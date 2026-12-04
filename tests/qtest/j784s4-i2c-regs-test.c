/*
 * QTest for the J784S4 I2C controllers' registers (ti-k3-i2c): reset
 * values on all ten instances, access (writable bits, read-only and
 * reserved bits, 8/16/32-bit accesses), the interrupt registers and line,
 * SYSC/SYSS soft reset, the LPSC module reset and gating (psc-gate=on),
 * the DMA registers and
 * SYSTEST. Values from TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 131 (I2C0,
 * workbook sheet 131) and TRM SPRUJ52E 12.1.3.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

static const struct {
    const char *name;
    uint64_t base;
} i2c[] = {
    { "main_i2c0", 0x02000000 }, { "main_i2c1", 0x02010000 },
    { "main_i2c2", 0x02020000 }, { "main_i2c3", 0x02030000 },
    { "main_i2c4", 0x02040000 }, { "main_i2c5", 0x02050000 },
    { "main_i2c6", 0x02060000 }, { "mcu_i2c0", 0x40b00000 },
    { "mcu_i2c1", 0x40b10000 }, { "wkup_i2c0", 0x42120000 },
};

#define REVNB_LO        0x00
#define REVNB_HI        0x04
#define SYSC            0x10
#define EOI             0x20
#define IRQSTATUS_RAW   0x24
#define IRQSTATUS       0x28
#define IRQENABLE_SET   0x2c
#define IRQENABLE_CLR   0x30
#define WE              0x34
#define DMARXENABLE_SET 0x38
#define DMATXENABLE_SET 0x3c
#define DMARXENABLE_CLR 0x40
#define DMATXENABLE_CLR 0x44
#define DMARXWAKE_EN    0x48
#define DMATXWAKE_EN    0x4c
#define IE              0x84
#define STAT            0x88
#define SYSS            0x90
#define BUF             0x94
#define CNT             0x98
#define DATA            0x9c
#define CON             0xa4
#define OA              0xa8
#define SA              0xac
#define PSC             0xb0
#define SCLL            0xb4
#define SCLH            0xb8
#define SYSTEST         0xbc
#define BUFSTAT         0xc0
#define OA1             0xc4
#define OA2             0xc8
#define OA3             0xcc
#define ACTOA           0xd0
#define SBLOCK          0xd4

#define ST_NACK  (1 << 1)
#define ST_ARDY  (1 << 2)
#define ST_RRDY  (1 << 3)
#define ST_XRDY  (1 << 4)
#define ST_AERR  (1 << 7)
#define ST_XUDF  (1 << 10)
#define ST_ROVR  (1 << 11)
#define CON_EN   (1 << 15)

/* sheet 131 reset values; every other register resets to 0 */
static const struct {
    uint32_t off;
    uint16_t reset;
} resets[] = {
    { REVNB_LO, 0x080c }, { REVNB_HI, 0x5040 }, { SYSC, 0x0001 },
    { EOI, 0 }, { IRQSTATUS_RAW, 0 }, { IRQSTATUS, 0 },
    { IRQENABLE_SET, 0 }, { IRQENABLE_CLR, 0 }, { WE, 0 },
    { DMARXENABLE_SET, 0 }, { DMATXENABLE_SET, 0 }, { DMARXENABLE_CLR, 0 },
    { DMATXENABLE_CLR, 0 }, { DMARXWAKE_EN, 0 }, { DMATXWAKE_EN, 0 },
    { IE, 0 }, { STAT, 0 }, { SYSS, 0 }, { BUF, 0 }, { CNT, 0 },
    { CON, 0 }, { OA, 0 }, { SA, 0x03ff }, { PSC, 0 }, { SCLL, 0 },
    { SCLH, 0 }, { SYSTEST, 0x01e0 }, { BUFSTAT, 0x8000 }, { OA1, 0 },
    { OA2, 0 }, { OA3, 0 }, { ACTOA, 0 }, { SBLOCK, 0 },
};

/* plain read/write registers: bits that stick when 0xffff is written */
static const struct {
    uint32_t off;
    uint16_t mask;
} rw[] = {
    { WE, 0x6f6f }, { DMARXWAKE_EN, 0x6f6f }, { DMATXWAKE_EN, 0x6f6f },
    { CNT, 0xffff }, { OA, 0xe3ff }, { SA, 0x03ff }, { PSC, 0x00ff },
    { SCLL, 0xffff }, { SCLH, 0xffff }, { OA1, 0x03ff }, { OA2, 0x03ff },
    { OA3, 0x03ff }, { SBLOCK, 0x000f }, { IE, 0x6fff },
};

static QTestState *init(void)
{
    return qtest_init("-machine j784s4-evm");
}

static void test_reset_values(void)
{
    QTestState *qts = init();

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        uint64_t b = i2c[i].base;

        for (int r = 0; r < ARRAY_SIZE(resets); r++) {
            g_assert_cmphex(qtest_readw(qts, b + resets[r].off), ==,
                            resets[r].reset);
            /* 32 bits wide, 31:16 reserved */
            g_assert_cmphex(qtest_readl(qts, b + resets[r].off), ==,
                            resets[r].reset);
        }
        /* DATA: an empty RX FIFO reads 0 and raises AERR */
        g_assert_cmphex(qtest_readw(qts, b + DATA), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW), ==, ST_AERR);
    }
    qtest_quit(qts);
}

static void test_access(void)
{
    QTestState *qts = init();

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        uint64_t b = i2c[i].base;

        for (int r = 0; r < ARRAY_SIZE(rw); r++) {
            qtest_writew(qts, b + rw[r].off, 0xffff);
            g_assert_cmphex(qtest_readw(qts, b + rw[r].off), ==, rw[r].mask);
            qtest_writew(qts, b + rw[r].off, 0);
            g_assert_cmphex(qtest_readw(qts, b + rw[r].off), ==, 0);
        }
        /* SYSC without SRST: CLKACTIVITY, IDLEMODE, ENAWAKEUP, AUTOIDLE */
        qtest_writew(qts, b + SYSC, 0xfffd);
        g_assert_cmphex(qtest_readw(qts, b + SYSC), ==, 0x031d);
        /* BUF: the FIFO clears read 0 */
        qtest_writew(qts, b + BUF, 0xffff);
        g_assert_cmphex(qtest_readw(qts, b + BUF), ==, 0xbfbf);
        qtest_writew(qts, b + BUF, 0);
        /* CON without I2C_EN: stored, bits 14 and 3:2 reserved */
        qtest_writew(qts, b + CON, 0x7ffc);
        g_assert_cmphex(qtest_readw(qts, b + CON), ==, 0x3ff0);
        qtest_writew(qts, b + CON, 0);
        /* read-only registers keep their value */
        qtest_writew(qts, b + REVNB_LO, 0xffff);
        qtest_writew(qts, b + REVNB_HI, 0);
        qtest_writew(qts, b + SYSS, 1);
        qtest_writew(qts, b + BUFSTAT, 0);
        qtest_writew(qts, b + ACTOA, 0xf);
        g_assert_cmphex(qtest_readw(qts, b + REVNB_LO), ==, 0x080c);
        g_assert_cmphex(qtest_readw(qts, b + REVNB_HI), ==, 0x5040);
        g_assert_cmphex(qtest_readw(qts, b + SYSS), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + BUFSTAT), ==, 0x8000);
        g_assert_cmphex(qtest_readw(qts, b + ACTOA), ==, 0);
        /* 32-bit writes ignore the reserved half */
        qtest_writel(qts, b + PSC, 0xffff0017);
        g_assert_cmphex(qtest_readl(qts, b + PSC), ==, 0x17);
        /* byte accesses: one byte of the register */
        qtest_writew(qts, b + SCLL, 0x0034);
        qtest_writeb(qts, b + SCLL + 1, 0x12);
        g_assert_cmphex(qtest_readw(qts, b + SCLL), ==, 0x1234);
        g_assert_cmphex(qtest_readb(qts, b + SCLL + 1), ==, 0x12);
        g_assert_cmphex(qtest_readb(qts, b + REVNB_LO + 1), ==, 0x08);
        g_assert_cmphex(qtest_readw(qts, b + REVNB_LO + 2), ==, 0);
        /* reserved offsets read 0 */
        g_assert_cmphex(qtest_readl(qts, b + 0x50), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0xfc), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * Every register group with 32-bit accesses only, as TI's SBL and PDK
 * drivers make them (j784s4's F2, 2026-11-29: QEMU's OMAP I2C refused
 * them). Sheet 131 gives every register Length 32 with bits 31:16
 * reserved: a 32-bit write sets bits 15:0 and ignores 31:16, a 32-bit
 * read gives bits 15:0 with 31:16 0. DATA is in the xfer test
 * (/j784s4-i2c/xfer/access32).
 */
static void test_access32(void)
{
    QTestState *qts = init();

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        uint64_t b = i2c[i].base;

        /* revision and the read-only registers */
        g_assert_cmphex(qtest_readl(qts, b + REVNB_LO), ==, 0x080c);
        g_assert_cmphex(qtest_readl(qts, b + REVNB_HI), ==, 0x5040);
        qtest_writel(qts, b + REVNB_LO, 0xffffffff);
        qtest_writel(qts, b + SYSS, 0xffffffff);
        qtest_writel(qts, b + BUFSTAT, 0);
        qtest_writel(qts, b + ACTOA, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + REVNB_LO), ==, 0x080c);
        g_assert_cmphex(qtest_readl(qts, b + SYSS), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + BUFSTAT), ==, 0x8000);
        g_assert_cmphex(qtest_readl(qts, b + ACTOA), ==, 0);

        /* plain R/W registers (WE, DMA wake, CNT, OA, SA, PSC, SCLL/H,
         * OA1-3, SBLOCK, IE): bits 31:16 of the write are dropped */
        for (int r = 0; r < ARRAY_SIZE(rw); r++) {
            qtest_writel(qts, b + rw[r].off, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + rw[r].off), ==, rw[r].mask);
            g_assert_cmphex(qtest_readw(qts, b + rw[r].off + 2), ==, 0);
            qtest_writel(qts, b + rw[r].off, 0xa5a50000);
            g_assert_cmphex(qtest_readl(qts, b + rw[r].off), ==, 0);
        }

        /* SYSC without SRST, then SRST: every register back to reset */
        qtest_writel(qts, b + SYSC, 0xfffffffd);
        g_assert_cmphex(qtest_readl(qts, b + SYSC), ==, 0x031d);
        qtest_writel(qts, b + PSC, 9);
        qtest_writel(qts, b + SYSC, 0x00020002);
        g_assert_cmphex(qtest_readl(qts, b + SYSC), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + PSC), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + SA), ==, 0x3ff);

        /* CON stored (no I2C_EN), BUF with its clears reading 0 */
        qtest_writel(qts, b + CON, 0xffff7ffc);
        g_assert_cmphex(qtest_readl(qts, b + CON), ==, 0x3ff0);
        qtest_writel(qts, b + CON, 0);
        qtest_writel(qts, b + BUF, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + BUF), ==, 0xbfbf);
        qtest_writel(qts, b + BUF, 0);

        /* I2C_EN and RDONE */
        qtest_writel(qts, b + CON, 0xffff0000 | CON_EN);
        g_assert_cmphex(qtest_readl(qts, b + CON), ==, CON_EN);
        g_assert_cmphex(qtest_readl(qts, b + SYSS), ==, 1);
        qtest_writel(qts, b + CON, 0);
        g_assert_cmphex(qtest_readl(qts, b + SYSS), ==, 0);
    }

    /* interrupt registers on wkup_i2c0: enables, SSB, W1C, EOI */
    {
        uint64_t b = 0x42120000;

        qtest_irq_intercept_out_named(qts, "/machine/soc/wkup_i2c0",
                                      "sysbus-irq");
        qtest_writel(qts, b + IRQENABLE_SET, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + IRQENABLE_SET), ==, 0x6fff);
        g_assert_cmphex(qtest_readl(qts, b + IRQENABLE_CLR), ==, 0x6fff);
        g_assert_cmphex(qtest_readl(qts, b + IE), ==, 0x6fff);
        qtest_writel(qts, b + IRQENABLE_CLR, 0xffff6ffd);
        g_assert_cmphex(qtest_readl(qts, b + IRQENABLE_SET), ==, ST_NACK);
        qtest_writel(qts, b + SYSTEST, 0xffff8800);   /* ST_EN | SSB */
        g_assert_cmphex(qtest_readl(qts, b + IRQSTATUS_RAW), ==,
                        ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY |
                        ST_NACK);
        g_assert_cmphex(qtest_readl(qts, b + STAT), ==,
                        ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY |
                        ST_NACK);
        g_assert_cmphex(qtest_readl(qts, b + IRQSTATUS), ==, ST_NACK);
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_writel(qts, b + EOI, 0);
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_writel(qts, b + IRQSTATUS, 0xffff0000 | ST_NACK);
        g_assert_false(qtest_get_irq(qts, 0));
        qtest_writel(qts, b + IRQSTATUS_RAW, 0xffff0000 | ST_ARDY);
        qtest_writel(qts, b + STAT, ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR);
        g_assert_cmphex(qtest_readl(qts, b + IRQSTATUS_RAW), ==, 0);
        qtest_writel(qts, b + SYSTEST, 0);
        g_assert_cmphex(qtest_readl(qts, b + SYSTEST), ==, 0x01e0);
        /* SYSTEST TMODE 3 with the lines through 32-bit accesses */
        qtest_writel(qts, b + SYSTEST, 0xffffb004);
        g_assert_cmphex(qtest_readl(qts, b + SYSTEST), ==,
                        0xb000 | 0x4 | 0x8 | 0x180);
        qtest_writel(qts, b + SYSTEST, 0);
    }

    /* DMA enables on mcu_i2c0: SET/CLR, a 0 bit has no effect */
    {
        uint64_t b = 0x40b00000;

        qtest_writel(qts, b + DMARXENABLE_SET, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + DMARXENABLE_SET), ==, 1);
        qtest_writel(qts, b + DMARXENABLE_CLR, 0xfffffffe);
        g_assert_cmphex(qtest_readl(qts, b + DMARXENABLE_CLR), ==, 1);
        qtest_writel(qts, b + DMARXENABLE_CLR, 1);
        g_assert_cmphex(qtest_readl(qts, b + DMARXENABLE_SET), ==, 0);
        qtest_writel(qts, b + DMATXENABLE_SET, 0xffff0001);
        g_assert_cmphex(qtest_readl(qts, b + DMATXENABLE_CLR), ==, 1);
        qtest_writel(qts, b + DMATXENABLE_CLR, 0xffff0001);
        g_assert_cmphex(qtest_readl(qts, b + DMATXENABLE_SET), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * IRQENABLE_SET/CLR and the legacy IE are one enable vector; IRQSTATUS is
 * the raw status masked by it (TRM 12.1.3.3.5); the line follows it.
 * SYSTEST SSB raises XRDY, RRDY, XUDF, ROVR, ARDY and NACK, only with
 * ST_EN (TRM 12.1.3.3.9).
 */
static void test_irq(void)
{
    QTestState *qts = init();
    uint64_t b = 0x42120000;    /* wkup_i2c0 */

    qtest_irq_intercept_out_named(qts, "/machine/soc/wkup_i2c0",
                                  "sysbus-irq");
    qtest_writew(qts, b + IRQENABLE_SET, 0xffff);
    g_assert_cmphex(qtest_readw(qts, b + IRQENABLE_SET), ==, 0x6fff);
    g_assert_cmphex(qtest_readw(qts, b + IRQENABLE_CLR), ==, 0x6fff);
    g_assert_cmphex(qtest_readw(qts, b + IE), ==, 0x6fff);
    qtest_writew(qts, b + IRQENABLE_CLR, 0x6ff9);
    g_assert_cmphex(qtest_readw(qts, b + IE), ==, ST_NACK | ST_ARDY);
    qtest_writew(qts, b + IE, 0);
    g_assert_cmphex(qtest_readw(qts, b + IRQENABLE_SET), ==, 0);

    /* SSB without ST_EN does nothing */
    qtest_writew(qts, b + SYSTEST, 1 << 11);
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW), ==, 0);
    qtest_writew(qts, b + SYSTEST, (1 << 15) | (1 << 11));
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW), ==,
                    ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY | ST_NACK);
    g_assert_cmphex(qtest_readw(qts, b + STAT), ==,
                    ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY | ST_NACK);
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writew(qts, b + IRQENABLE_SET, ST_NACK);
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS), ==, ST_NACK);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writew(qts, b + EOI, 0);              /* line 0: still pending */
    g_assert_true(qtest_get_irq(qts, 0));
    /* W1C through IRQSTATUS, IRQSTATUS_RAW and the legacy STAT */
    qtest_writew(qts, b + IRQSTATUS, ST_NACK);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW) & ST_NACK, ==, 0);
    qtest_writew(qts, b + IRQSTATUS_RAW, ST_ARDY);
    qtest_writew(qts, b + STAT, ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR);
    g_assert_cmphex(qtest_readw(qts, b + IRQSTATUS_RAW), ==, 0);
    qtest_quit(qts);
}

/*
 * SYSC SRST resets every register (SYSC to 1); SYSS RDONE is set only
 * once I2C_EN is 1 (TRM 12.1.3.3.3).
 */
static void test_soft_reset(void)
{
    QTestState *qts = init();

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        uint64_t b = i2c[i].base;

        qtest_writew(qts, b + SYSC, 0x031c);
        qtest_writew(qts, b + PSC, 9);
        qtest_writew(qts, b + IRQENABLE_SET, 0x1f);
        qtest_writew(qts, b + CON, CON_EN);
        g_assert_cmphex(qtest_readw(qts, b + SYSS), ==, 1);
        qtest_writew(qts, b + CON, 0);
        g_assert_cmphex(qtest_readw(qts, b + SYSS), ==, 0);
        qtest_writew(qts, b + SYSC, 2);
        g_assert_cmphex(qtest_readw(qts, b + SYSC), ==, 1);
        g_assert_cmphex(qtest_readw(qts, b + PSC), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + IRQENABLE_SET), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + SA), ==, 0x3ff);
        g_assert_cmphex(qtest_readw(qts, b + SYSS), ==, 0);
        qtest_writew(qts, b + CON, CON_EN);
        g_assert_cmphex(qtest_readw(qts, b + SYSS), ==, 1);
    }
    qtest_quit(qts);
}

/* DMA enables (stored only: DMA is not supported on the J784S4) */
static void test_dma_regs(void)
{
    QTestState *qts = init();
    uint64_t b = 0x40b00000;    /* mcu_i2c0 */

    qtest_writew(qts, b + DMARXENABLE_SET, 0xffff);
    g_assert_cmphex(qtest_readw(qts, b + DMARXENABLE_SET), ==, 1);
    g_assert_cmphex(qtest_readw(qts, b + DMARXENABLE_CLR), ==, 1);
    g_assert_cmphex(qtest_readw(qts, b + DMATXENABLE_SET), ==, 0);
    qtest_writew(qts, b + DMATXENABLE_SET, 1);
    qtest_writew(qts, b + DMARXENABLE_CLR, 1);
    g_assert_cmphex(qtest_readw(qts, b + DMARXENABLE_SET), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + DMATXENABLE_CLR), ==, 1);
    qtest_writew(qts, b + DMATXENABLE_CLR, 0);  /* 0: no effect */
    g_assert_cmphex(qtest_readw(qts, b + DMATXENABLE_SET), ==, 1);
    qtest_writew(qts, b + DMATXENABLE_CLR, 1);
    g_assert_cmphex(qtest_readw(qts, b + DMATXENABLE_SET), ==, 0);
    qtest_quit(qts);
}

/*
 * SYSTEST: in functional mode the four *_FUNC bits read the idle bus high
 * and SCL_O/SDA_O are read-only; with ST_EN and TMODE 3 the lines follow
 * SCL_O and SDA_O (TRM 12.1.3.3.9, as Linux's and U-Boot's bus recovery
 * use them).
 */
static void test_systest(void)
{
    QTestState *qts = init();
    uint64_t b = 0x02000000;

    qtest_writew(qts, b + SYSTEST, 0x0005);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x01e0);
    qtest_writew(qts, b + SYSTEST, 0xb000 | 0x4);     /* SCL_O 1, SDA_O 0 */
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==,
                    0xb000 | 0x4 | 0x8 | 0x180);
    qtest_writew(qts, b + SYSTEST, 0xb000 | 0x1);     /* SCL_O 0, SDA_O 1 */
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==,
                    0xb000 | 0x1 | 0x2 | 0x060);
    qtest_writew(qts, b + SYSTEST, 0xb000);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb000);
    /* FREE and SCCB_E_O are stored */
    qtest_writew(qts, b + SYSTEST, 0x4010);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x4010 | 0x1e0);
    qtest_writew(qts, b + SYSTEST, 0);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x01e0);
    qtest_quit(qts);
}

/*
 * A stuck bus (TRM 12.1.3.2.2.10 note): with a device holding SDA low
 * (input "line-held" 1) software sends nine SCL pulses through SYSTEST
 * TMODE 3 and reads SDA back; the line reads low until the device lets
 * go. A held SCL reads low whatever SCL_O drives. In functional mode the
 * held line's *_I_FUNC bit reads 0.
 */
static void test_bus_clear(void)
{
    QTestState *qts = init();
    uint64_t b = 0x02000000;
    const char *path = "/machine/soc/main_i2c0";

    qtest_set_irq_in(qts, path, "line-held", 1, 1);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x01a0);
    qtest_writew(qts, b + SYSTEST, 0xb000 | 0x5);     /* SCL_O 1, SDA_O 1 */
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb1ad);
    for (int i = 0; i < 9; i++) {
        qtest_writew(qts, b + SYSTEST, 0xb000 | 0x1); /* SCL_O 0 */
        g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb021);
        qtest_writew(qts, b + SYSTEST, 0xb000 | 0x5); /* SCL_O 1 */
        g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb1ad);
    }
    qtest_set_irq_in(qts, path, "line-held", 1, 0);   /* released */
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb1ef);

    qtest_set_irq_in(qts, path, "line-held", 0, 1);   /* SCL held */
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0xb0e7);
    qtest_writew(qts, b + SYSTEST, 0);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x00e0);
    qtest_set_irq_in(qts, path, "line-held", 0, 0);
    g_assert_cmphex(qtest_readw(qts, b + SYSTEST), ==, 0x01e0);
    qtest_quit(qts);
}

/*
 * HS mode exists only on I2C0, MCU_I2C0 and WKUP_I2C0 (TRM SPRUJ52E
 * 5.5.19.2, 5.5.19.3): the property the SoC sets per instance.
 */
static void test_hs_capable(void)
{
    QTestState *qts = init();

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        g_autofree char *path = g_strdup_printf("/machine/soc/%s",
                                                i2c[i].name);
        bool hs = !strcmp(i2c[i].name, "main_i2c0") ||
                  !strcmp(i2c[i].name, "mcu_i2c0") ||
                  !strcmp(i2c[i].name, "wkup_i2c0");

        g_assert_cmpint(qtest_qom_get_bool(qts, path, "hs-capable"), ==, hs);
    }
    qtest_quit(qts);
}

/*
 * The LPSC module reset (TRM SPRUJ52E 5.3.2 mod_g_rst_n; LPSCs of 5.2.2
 * Tables 5-11 and 5-13: PSC0 LPSC 7 I2C0, 46 I2C1-3, 47 I2C4-6; WKUP_PSC0
 * LPSC 0 MCU_I2C0-1, 3 WKUP_I2C0): SwRstDisable and SyncReset reset the
 * controllers of the LPSC and no other; Disable (clock off, reset
 * released) keeps the registers.
 */
static bool lpsc_set(QTestState *qts, uint64_t psc, int pd, int lpsc,
                     uint32_t next)
{
    qtest_writel(qts, psc + 0x300 + pd * 4, 1);
    qtest_writel(qts, psc + 0xa00 + lpsc * 4,
                 (qtest_readl(qts, psc + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    qtest_writel(qts, psc + 0x120, 1u << pd);
    return (qtest_readl(qts, psc + 0x800 + lpsc * 4) & 0x1f) == next;
}

static void test_lpsc_reset(void)
{
    static const struct {
        uint64_t psc;
        int pd, lpsc;
        uint16_t insts;             /* bit n: i2c[n] */
    } l[] = {
        { 0x00400000, 0, 7, 0x001 }, { 0x00400000, 1, 46, 0x00e },
        { 0x00400000, 1, 47, 0x070 }, { 0x42000000, 0, 0, 0x180 },
        { 0x42000000, 0, 3, 0x200 },
    };
    QTestState *qts = init();

    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 3));
    }
    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        for (uint32_t st = 0; st <= 2; st++) {
            for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
                uint64_t b = i2c[i].base;

                qtest_writew(qts, b + CON, 0);
                qtest_writew(qts, b + SYSC, 0x0314);
                qtest_writew(qts, b + IRQENABLE_SET, 0x1f);
                qtest_writew(qts, b + BUF, 0x0707);
                qtest_writew(qts, b + OA, 0x22);
                qtest_writew(qts, b + SA, 0x50);
                qtest_writew(qts, b + PSC, 23);
                qtest_writew(qts, b + SCLL, 13);
                qtest_writew(qts, b + SYSTEST, 0x4000);
                qtest_writew(qts, b + CON, CON_EN);
            }
            g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, st));
            g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 3));
            for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
                uint64_t b = i2c[i].base;
                bool reset = st < 2 && (l[k].insts & (1 << i));

                if (!reset) {
                    g_assert_cmphex(qtest_readw(qts, b + OA), ==, 0x22);
                    g_assert_cmphex(qtest_readw(qts, b + SYSC), ==, 0x0314);
                    g_assert_cmphex(qtest_readw(qts, b + CON), ==, CON_EN);
                    g_assert_cmphex(qtest_readw(qts, b + PSC), ==, 23);
                    continue;
                }
                for (int r = 0; r < ARRAY_SIZE(resets); r++) {
                    g_assert_cmphex(qtest_readw(qts, b + resets[r].off), ==,
                                    resets[r].reset);
                }
            }
        }
    }
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 12.1.3.4.1.1.1.1: before the set-up, software enables the
 * module's clocks through its PSC module (LPSCs as in lpsc-reset above).
 * With the machine's psc-gate=on (hw/arm/ti-j784s4-psc-gate.c, HW-VERIFY
 * (psc): what silicon returns for an access to an unclocked module TI
 * does not say) a controller whose LPSC is not Enable reads 0 and drops
 * writes, so a set-up done before the LPSC step is lost; once the LPSC is
 * Enable the controller answers with its workbook resets and a set-up
 * holds; Disable gates it again and keeps the registers. Only the
 * controllers of the LPSC are gated; MCU_I2C0-1 are in WKUP_PSC0's
 * always-on LPSC 0 and always answer.
 */
static void test_lpsc_gate(void)
{
    static const struct {
        uint64_t psc;
        int pd, lpsc;
        uint16_t insts;             /* bit n: i2c[n] */
    } l[] = {
        { 0x00400000, 0, 7, 0x001 }, { 0x00400000, 1, 46, 0x00e },
        { 0x00400000, 1, 47, 0x070 }, { 0x42000000, 0, 3, 0x200 },
    };
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");

    /* every gated LPSC off (SwRstDisable): the set-up is lost */
    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 0));
    }
    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        uint64_t b = i2c[i].base;
        bool gated = !(i == 7 || i == 8);

        g_test_message("%s off", i2c[i].name);
        qtest_writew(qts, b + PSC, 23);
        qtest_writew(qts, b + OA, 0x22);
        g_assert_cmphex(qtest_readw(qts, b + REVNB_LO), ==,
                        gated ? 0 : 0x080c);
        g_assert_cmphex(qtest_readw(qts, b + SYSC), ==, gated ? 0 : 0x0001);
        g_assert_cmphex(qtest_readw(qts, b + PSC), ==, gated ? 0 : 23);
        g_assert_cmphex(qtest_readw(qts, b + OA), ==, gated ? 0 : 0x22);
    }
    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        /* Enable: this LPSC's controllers answer, at their resets */
        g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 3));
        for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
            uint64_t b = i2c[i].base;
            bool on = (i == 7 || i == 8);

            for (int j = 0; j <= k; j++) {
                on |= !!(l[j].insts & (1 << i));
            }
            g_test_message("LPSC %d Enable: %s", l[k].lpsc, i2c[i].name);
            g_assert_cmphex(qtest_readw(qts, b + REVNB_LO), ==,
                            on ? 0x080c : 0);
            if (l[k].insts & (1 << i)) {
                for (int r = 0; r < ARRAY_SIZE(resets); r++) {
                    g_assert_cmphex(qtest_readw(qts, b + resets[r].off), ==,
                                    resets[r].reset);
                }
                /* the set-up now holds */
                qtest_writew(qts, b + PSC, 23);
                qtest_writew(qts, b + OA, 0x22);
                g_assert_cmphex(qtest_readw(qts, b + PSC), ==, 23);
                g_assert_cmphex(qtest_readw(qts, b + OA), ==, 0x22);
            }
        }
    }
    /* Disable gates each LPSC's controllers alone; Enable: kept */
    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 2));
        for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
            uint64_t b = i2c[i].base;
            bool mine = l[k].insts & (1 << i);

            g_assert_cmphex(qtest_readw(qts, b + REVNB_LO), ==,
                            mine ? 0 : 0x080c);
            if (mine) {
                qtest_writew(qts, b + PSC, 7);
                g_assert_cmphex(qtest_readw(qts, b + PSC), ==, 0);
            }
        }
        g_assert_true(lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, 3));
        for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
            if (l[k].insts & (1 << i)) {
                g_assert_cmphex(qtest_readw(qts, i2c[i].base + PSC), ==, 23);
                g_assert_cmphex(qtest_readw(qts, i2c[i].base + OA), ==,
                                0x22);
            }
        }
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-i2c/regs/reset", test_reset_values);
    qtest_add_func("/j784s4-i2c/regs/access", test_access);
    qtest_add_func("/j784s4-i2c/regs/access32", test_access32);
    qtest_add_func("/j784s4-i2c/regs/irq", test_irq);
    qtest_add_func("/j784s4-i2c/regs/soft-reset", test_soft_reset);
    qtest_add_func("/j784s4-i2c/regs/dma", test_dma_regs);
    qtest_add_func("/j784s4-i2c/regs/systest", test_systest);
    qtest_add_func("/j784s4-i2c/regs/bus-clear", test_bus_clear);
    qtest_add_func("/j784s4-i2c/regs/hs-capable", test_hs_capable);
    qtest_add_func("/j784s4-i2c/regs/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-i2c/regs/lpsc-gate", test_lpsc_gate);
    return g_test_run();
}
